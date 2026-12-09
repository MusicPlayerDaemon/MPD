// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "Discovery.hxx"
#include "ContentDirectoryService.hxx"
#include "Device.hxx"
#include "Log.hxx"
#include "Error.hxx"
#include "lib/curl/AsyncRequest.hxx"
#include "lib/curl/Global.hxx"
#include "lib/curl/Handler.hxx"
#include "lib/curl/HttpStatusError.hxx"
#include "event/Call.hxx"
#include "event/InjectEvent.hxx"
#include "util/ByteSizes.hxx"
#include "util/DeleteDisposer.hxx"
#include "util/ScopeExit.hxx"
#include "util/SpanCast.hxx"
#include "util/StringCompare.hxx"

#include <upnptools.h>

#include <algorithm>
#include <stdexcept>

#include <stdlib.h>

using std::string_view_literals::operator""sv;

class UPnPDeviceDirectory::ContentDirectoryDescriptor {
public:
	UPnPDevice device;

	/**
	 * The time stamp when this device expires.
	 */
	std::chrono::steady_clock::time_point expires;

	ContentDirectoryDescriptor(std::chrono::steady_clock::time_point last,
				   std::chrono::steady_clock::duration exp) noexcept
		:expires(last + exp + std::chrono::seconds(20)) {}

	void Refresh(std::chrono::steady_clock::time_point last,
		     std::chrono::steady_clock::duration exp) noexcept {
		expires = last + exp + std::chrono::seconds(20);
	}

	void Parse(std::string_view url, std::string_view description) {
		device.Parse(url, description);
	}
};

class UPnPDeviceDirectory::Downloader final
	: public IntrusiveListHook<>, CurlResponseHandler
{
	InjectEvent defer_start_event;

	UPnPDeviceDirectory &parent;

	std::string id;
	const std::string url;
	const std::chrono::steady_clock::duration expires;

	Curl::AsyncRequest request;

	std::string data;

public:
	Downloader(UPnPDeviceDirectory &_parent,
		   const UpnpDiscovery &disco);

	const std::string &GetId() const noexcept {
		return id;
	}

	void Start() noexcept {
		defer_start_event.Schedule();
	}

	void Destroy() noexcept;

private:
	void OnDeferredStart() noexcept {
		try {
			request.Start();
		} catch (...) {
			OnError(std::current_exception());
		}
	}

	/* virtual methods from CurlResponseHandler */
	void OnHeaders(unsigned status, Curl::Headers &&headers) override;
	void OnData(std::span<const std::byte> data) override;
	void OnEnd() override;
	void OnError(std::exception_ptr e) noexcept override;
};

/**
 * Device descriptions are small XML documents; this limit protects
 * against (malicious) servers sending endless responses.
 */
static constexpr std::size_t MAX_DEVICE_DESCRIPTION_SIZE = 256_KiB;

static constexpr std::chrono::seconds DEVICE_DESCRIPTION_TIMEOUT{30};

/**
 * Limits which protect against a flood of SSDP packets from a
 * (malicious) LAN host.
 */
static constexpr std::size_t MAX_DOWNLOADS = 16;
static constexpr std::size_t MAX_DEVICES = 256;
static constexpr std::chrono::seconds MAX_EXPIRES = std::chrono::hours{24};

/**
 * Obtain the (clamped) "max-age" from the SSDP packet.
 */
[[gnu::pure]]
static std::chrono::steady_clock::duration
GetExpires(const UpnpDiscovery &disco) noexcept
{
	return std::min<std::chrono::seconds>(std::chrono::seconds(UpnpDiscovery_get_Expires(&disco)),
					      MAX_EXPIRES);
}

UPnPDeviceDirectory::Downloader::Downloader(UPnPDeviceDirectory &_parent,
					    const UpnpDiscovery &disco)
	:defer_start_event(_parent.GetEventLoop(),
			   BIND_THIS_METHOD(OnDeferredStart)),
	 parent(_parent),
	 id(UpnpDiscovery_get_DeviceID_cstr(&disco)),
	 url(UpnpDiscovery_get_Location_cstr(&disco)),
	 expires(GetExpires(disco)),
	 request(*parent.curl, url.c_str(), *this)
{
	/* the URL comes from a SSDP packet which can be sent by any
	   LAN host; don't let it make us use other protocols (e.g.
	   "file://" or "gopher://") */
	if (!StringStartsWithIgnoreCase(url, "http://"sv) &&
	    !StringStartsWithIgnoreCase(url, "https://"sv))
		throw std::runtime_error{"Unsupported UPnP device description URL"};

	request.GetEasy().SetTimeout(DEVICE_DESCRIPTION_TIMEOUT);

	const std::lock_guard protect{parent.mutex};
	parent.downloaders.push_back(*this);
}

void
UPnPDeviceDirectory::Downloader::Destroy() noexcept
{
	const std::lock_guard protect{parent.mutex};
	unlink();
	delete this;
}

void
UPnPDeviceDirectory::Downloader::OnHeaders(unsigned status,
					   Curl::Headers &&)
{
	if (status != 200)
		throw HttpStatusError(status,
				      "Failed to download UPnP device description");
}

void
UPnPDeviceDirectory::Downloader::OnData(std::span<const std::byte> src)
{
	if (data.size() + src.size() > MAX_DEVICE_DESCRIPTION_SIZE)
		throw std::runtime_error{"UPnP device description is too large"};

	data.append(ToStringView(src));
}

void
UPnPDeviceDirectory::Downloader::OnEnd()
{
	AtScopeExit(this) { Destroy(); };

	ContentDirectoryDescriptor d(std::chrono::steady_clock::now(),
				     expires);

	try {
		d.Parse(url, data);
	} catch (...) {
		LogError(std::current_exception());
		return;
	}

	parent.LockAdd(std::move(id), std::move(d));
}

void
UPnPDeviceDirectory::Downloader::OnError(std::exception_ptr e) noexcept
{
	LogError(e);
	Destroy();
}

// The service type string we are looking for.
static constexpr char ContentDirectorySType[] = "urn:schemas-upnp-org:service:ContentDirectory:1";

// We don't include a version in comparisons, as we are satisfied with
// version 1
[[gnu::pure]]
static bool
isCDService(std::string_view st) noexcept
{
	std::string_view prefix = ContentDirectorySType;
	prefix.remove_suffix(2);

	return st.starts_with(prefix);
}

// The type of device we're asking for in search
static constexpr char MediaServerDType[] = "urn:schemas-upnp-org:device:MediaServer:1";

[[gnu::pure]]
static bool
isMSDevice(std::string_view st) noexcept
{
	std::string_view prefix = MediaServerDType;
	prefix.remove_suffix(2);

	return st.starts_with(prefix);
}

static void
AnnounceFoundUPnP(UPnPDiscoveryListener &listener, const UPnPDevice &device) noexcept
{
	for (const auto &service : device.services)
		if (isCDService(service.serviceType))
			listener.FoundUPnP(ContentDirectoryService(device,
								   service));
}

static void
AnnounceLostUPnP(UPnPDiscoveryListener &listener, const UPnPDevice &device) noexcept
{
	for (const auto &service : device.services)
		if (isCDService(service.serviceType))
			listener.LostUPnP(ContentDirectoryService(device,
								  service));
}

inline void
UPnPDeviceDirectory::LockAdd(std::string &&id, ContentDirectoryDescriptor &&d) noexcept
{
	const std::lock_guard protect{mutex};

	if (directories.size() >= MAX_DEVICES && !directories.contains(id))
		/* too many devices */
		return;

	const auto i = directories.insert_or_assign(std::move(id), std::move(d)).first;

	if (listener != nullptr)
		AnnounceFoundUPnP(*listener, i->second.device);
}

inline void
UPnPDeviceDirectory::LockRemove(const std::string_view id) noexcept
{
	const std::lock_guard protect{mutex};

	if (auto i = directories.find(id); i != directories.end()) {
		if (listener != nullptr)
			AnnounceLostUPnP(*listener, i->second.device);

		directories.erase(i);
	}
}

inline bool
UPnPDeviceDirectory::LockRefresh(const UpnpDiscovery &disco) noexcept
{
	const std::string_view id = UpnpDiscovery_get_DeviceID_cstr(&disco);

	const std::lock_guard protect{mutex};

	if (auto i = directories.find(id); i != directories.end()) {
		/* already known: just refresh its expiry */
		i->second.Refresh(std::chrono::steady_clock::now(),
				  GetExpires(disco));
		return true;
	}

	if (downloaders.size() >= MAX_DOWNLOADS)
		/* too many downloads already; ignore this one (the
		   device will announce itself again) */
		return true;

	/* is it being downloaded already? */
	return std::any_of(downloaders.begin(), downloaders.end(),
			   [id](const Downloader &d){
				   return d.GetId() == id;
			   });
}

inline int
UPnPDeviceDirectory::OnAlive(const UpnpDiscovery *disco) noexcept
{
	if (isMSDevice(UpnpDiscovery_get_DeviceType_cstr(disco)) ||
	    isCDService(UpnpDiscovery_get_ServiceType_cstr(disco))) {
		if (LockRefresh(*disco))
			/* don't download the description of a known
			   device again (which a flood of SSDP packets
			   could abuse) */
			return UPNP_E_SUCCESS;

		try {
			auto *downloader = new Downloader(*this, *disco);
			downloader->Start();
		} catch (...) {
			LogError(std::current_exception());
			return UPNP_E_SUCCESS;
		}
	}

	return UPNP_E_SUCCESS;
}

inline int
UPnPDeviceDirectory::OnByeBye(const UpnpDiscovery *disco) noexcept
{
	if (isMSDevice(UpnpDiscovery_get_DeviceType_cstr(disco)) ||
	    isCDService(UpnpDiscovery_get_ServiceType_cstr(disco))) {
		// Device signals it is going off.
		LockRemove(UpnpDiscovery_get_DeviceID_cstr(disco));
	}

	return UPNP_E_SUCCESS;
}

// This gets called for all libupnp asynchronous events, in a libupnp
// thread context.
// Example: ContentDirectories appearing and disappearing from the network
// We queue a task for our worker thread(s)
int
UPnPDeviceDirectory::Invoke(Upnp_EventType et, const void *evp) noexcept
{
	switch (et) {
	case UPNP_DISCOVERY_SEARCH_RESULT:
	case UPNP_DISCOVERY_ADVERTISEMENT_ALIVE:
		{
			auto *disco = (const UpnpDiscovery *)evp;
			return OnAlive(disco);
		}

	case UPNP_DISCOVERY_ADVERTISEMENT_BYEBYE:
		{
			auto *disco = (const UpnpDiscovery *)evp;
			return OnByeBye(disco);
		}

	default:
		// Ignore other events for now
		break;
	}

	return UPNP_E_SUCCESS;
}

void
UPnPDeviceDirectory::ExpireDevices() noexcept
{
	const auto now = std::chrono::steady_clock::now();
	bool didsomething = false;

	std::erase_if(directories, [this, now, &didsomething](const auto &i){
		const auto &d = i.second;
		bool expired = now > d.expires;
		if (expired) {
			didsomething = true;

			if (listener != nullptr)
				AnnounceLostUPnP(*listener, d.device);
		}

		return expired;
	});

	if (didsomething) {
		try {
			Search();
		} catch (...) {
			LogError(std::current_exception());
		}
	}
}

UPnPDeviceDirectory::UPnPDeviceDirectory(EventLoop &event_loop,
					 UpnpClient_Handle _handle,
					 UPnPDiscoveryListener *_listener)
	:curl(event_loop), handle(_handle),
	 listener(_listener)
{
}

UPnPDeviceDirectory::~UPnPDeviceDirectory() noexcept
{
	/* libupnp may still have pending callbacks with our cookie
	   (e.g. search results); this waits for running ones and
	   ignores later ones */
	UnregisterUpnpCallback();

	BlockingCall(GetEventLoop(), [this]() {
		const std::lock_guard protect{mutex};
		downloaders.clear_and_dispose(DeleteDisposer());
	});
}

inline EventLoop &
UPnPDeviceDirectory::GetEventLoop() const noexcept
{
	return curl->GetEventLoop();
}

void
UPnPDeviceDirectory::Start()
{
	Search();
}

void
UPnPDeviceDirectory::Search()
{
	const auto now = std::chrono::steady_clock::now();
	if (now - last_search < std::chrono::seconds(10))
		return;
	last_search = now;

	// We search both for device and service just in case.
	int code = UpnpSearchAsync(handle, search_timeout,
				   ContentDirectorySType, GetUpnpCookie());
	if (code != UPNP_E_SUCCESS)
		throw Upnp::MakeError(code, "UpnpSearchAsync() failed");

	code = UpnpSearchAsync(handle, search_timeout,
			       MediaServerDType, GetUpnpCookie());
	if (code != UPNP_E_SUCCESS)
		throw Upnp::MakeError(code, "UpnpSearchAsync() failed");
}

std::vector<ContentDirectoryService>
UPnPDeviceDirectory::GetDirectories() noexcept
{
	const std::lock_guard protect{mutex};

	ExpireDevices();

	std::vector<ContentDirectoryService> out;
	for (const auto &[id, descriptor] : directories) {
		for (const auto &service : descriptor.device.services) {
			if (isCDService(service.serviceType)) {
				out.emplace_back(descriptor.device, service);
			}
		}
	}

	return out;
}

ContentDirectoryService
UPnPDeviceDirectory::GetServer(std::string_view friendly_name)
{
	const std::lock_guard protect{mutex};

	ExpireDevices();

	for (const auto &[id, i] : directories) {
		const auto &device = i.device;

		if (device.friendlyName != friendly_name)
			continue;

		for (const auto &service : device.services)
			if (isCDService(service.serviceType))
				return {device, service};
	}

	throw std::runtime_error("Server not found");
}
