// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "FingerprintCommands.hxx"
#include "Request.hxx"
#include "LocateUri.hxx"
#include "lib/chromaprint/DecoderClient.hxx"
#include "decoder/DecoderAPI.hxx"
#include "decoder/DecoderList.hxx"
#include "decoder/Memory.hxx"
#include "storage/StorageInterface.hxx"
#include "client/Client.hxx"
#include "client/Response.hxx"
#include "client/ThreadBackgroundCommand.hxx"
#include "db/Features.hxx" // for ENABLE_DATABASE
#include "db/DatabaseError.hxx"
#include "db/DatabaseSong.hxx"
#include "song/DetachedSong.hxx"
#include "input/InputStream.hxx"
#include "input/LocalOpen.hxx"
#include "input/Handler.hxx"
#include "thread/Mutex.hxx"
#include "thread/Cond.hxx"
#include "system/Error.hxx"
#include "uri/Extract.hxx"
#include "util/MimeType.hxx"

#include <fmt/format.h>

#include <optional>

class GetChromaprintCommand final
	: public ThreadBackgroundCommand, ChromaprintDecoderClient, InputStreamHandler
{
	Mutex mutex;
	Cond cond;

	const std::string uri;
	const AllocatedPath path;

	bool cancel = false;

	std::string fingerprint;

	/**
	 * The stream loaded into memory for plugins implementing
	 * memory_decode().
	 */
	DecoderMemory memory;

public:
	GetChromaprintCommand(Client &_client, std::string &&_uri,
			      AllocatedPath &&_path,
			      SongTime _start_time, SongTime _end_time) noexcept
		:ThreadBackgroundCommand(_client),
		 uri(std::move(_uri)), path(std::move(_path))
	{
		SetRange(_start_time, _end_time);
	}

protected:
	void Run() override;

	void SendResponse(Response &r) noexcept override {
		r.Fmt("chromaprint: {}\n",
		      fingerprint);
	}

	void CancelThread() noexcept override {
		const std::lock_guard lock{mutex};
		cancel = true;
		cond.notify_one();
	}

private:
	/**
	 * Throw #StopDecoder if the command was cancelled.
	 */
	void CheckCancel() {
		const std::lock_guard lock{mutex};
		if (cancel)
			throw StopDecoder();
	}

	void DecodeStream(InputStream &is, std::string_view suffix,
			  const DecoderPlugin &plugin);

	[[nodiscard]]
	bool CheckDecodeStream(InputStream &is, std::string_view suffix,
			       const DecoderPlugin &plugin);

	void DecodeStream(InputStream &is);
	bool DecodeContainer(std::string_view suffix, const DecoderPlugin &plugin);
	bool DecodeContainer(std::string_view suffix);
	bool DecodeFile(std::string_view suffix, InputStream &is,
			const DecoderPlugin &plugin);
	void DecodeFile();

	/* virtual methods from class DecoderClient */
	InputStreamPtr OpenUri(std::string_view uri) override;
	size_t Read(InputStream &is,
		    std::span<std::byte> dest) noexcept override;

	/* virtual methods from class InputStreamHandler */
	void OnInputStreamReady() noexcept override {
		cond.notify_one();
	}

	void OnInputStreamAvailable() noexcept override {
		cond.notify_one();
	}
};

inline void
GetChromaprintCommand::DecodeStream(InputStream &input_stream,
				    std::string_view suffix,
				    const DecoderPlugin &plugin)
{
	assert(plugin.SupportsStreamDecode());
	assert(input_stream.IsReady());

	CheckCancel();

	/* rewind the stream, so each plugin gets a fresh start */
	try {
		input_stream.LockRewind();
	} catch (...) {
	}

	if (plugin.stream_decode != nullptr)
		plugin.StreamDecode(*this, input_stream);
	else if (const auto src = memory.Get(this, input_stream);
		 !src.empty())
		plugin.MemoryDecode(*this, src, suffix);
}

[[gnu::pure]]
static bool
decoder_check_plugin_mime(const DecoderPlugin &plugin,
			  const InputStream &is) noexcept
{
	assert(plugin.SupportsStreamDecode());

	const char *mime_type = is.GetMimeType();
	return mime_type != nullptr &&
		plugin.SupportsMimeType(GetMimeTypeBase(mime_type));
}

[[gnu::pure]]
static bool
decoder_check_plugin_suffix(const DecoderPlugin &plugin,
			    std::string_view suffix) noexcept
{
	assert(plugin.SupportsStreamDecode());

	return !suffix.empty() && plugin.SupportsSuffix(suffix);
}

[[gnu::pure]]
static bool
decoder_check_plugin(const DecoderPlugin &plugin, const InputStream &is,
		     std::string_view suffix) noexcept
{
	return plugin.SupportsStreamDecode() &&
		(decoder_check_plugin_mime(plugin, is) ||
		 decoder_check_plugin_suffix(plugin, suffix));
}

inline bool
GetChromaprintCommand::CheckDecodeStream(InputStream &is,
					 std::string_view suffix,
					 const DecoderPlugin &plugin)
{
	if (!decoder_check_plugin(plugin, is, suffix))
		return false;

	ChromaprintDecoderClient::Reset();

	DecodeStream(is, suffix, plugin);
	return IsReady();
}

inline void
GetChromaprintCommand::DecodeStream(InputStream &is)
{
	const auto suffix = UriGetSuffix(uri);

	for (const auto &plugin : GetEnabledDecoderPlugins()) {
		if (CheckDecodeStream(is, suffix, plugin))
			break;
	}
}

inline bool
GetChromaprintCommand::DecodeContainer(std::string_view suffix,
				       const DecoderPlugin &plugin)
{
	if (plugin.container_scan == nullptr ||
	    plugin.file_decode == nullptr ||
	    !plugin.SupportsSuffix(suffix))
		return false;

	ChromaprintDecoderClient::Reset();

	plugin.FileDecode(*this, path);
	return IsReady();
}

inline bool
GetChromaprintCommand::DecodeContainer(std::string_view suffix)
{
	for (const auto &plugin : GetEnabledDecoderPlugins()) {
		if (DecodeContainer(suffix, plugin))
			return true;
	}

	return false;
}

inline bool
GetChromaprintCommand::DecodeFile(std::string_view suffix, InputStream &is,
				  const DecoderPlugin &plugin)
{
	if (!plugin.SupportsSuffix(suffix))
		return false;

	CheckCancel();

	ChromaprintDecoderClient::Reset();

	if (plugin.file_decode != nullptr) {
		plugin.FileDecode(*this, path);
		return IsReady();
	} else if (plugin.SupportsStreamDecode()) {
		DecodeStream(is, suffix, plugin);
		return IsReady();
	} else
		return false;
}

inline void
GetChromaprintCommand::DecodeFile()
{
	const char *_suffix = PathTraitsUTF8::GetFilenameSuffix(uri.c_str());
	if (_suffix == nullptr)
		return;

	const std::string_view suffix{_suffix};

	InputStreamPtr input_stream;

	try {
		input_stream = OpenLocalInputStream(path, mutex);
	} catch (const std::system_error &e) {
		if (IsPathNotFound(e) &&
		    /* ENOTDIR means this may be a path inside a
		       "container" file */
		    DecodeContainer(suffix))
			return;

		throw;
	}

	assert(input_stream);

	input_stream->SetHandler(this);

	for (const auto &plugin : GetEnabledDecoderPlugins()) {
		if (DecodeFile(suffix, *input_stream, plugin))
			break;
	}
}

void
GetChromaprintCommand::Run()
{
	try {
		if (!path.IsNull())
			DecodeFile();
		else
			DecodeStream(*OpenUri(uri));
	} catch (StopDecoder) {
		/* thrown by CheckCancel() or by a decoder plugin at
		   the end of the song (e.g. Opus) */
	}

	ChromaprintDecoderClient::Finish();
	fingerprint = GetFingerprint();
}

InputStreamPtr
GetChromaprintCommand::OpenUri(std::string_view uri2)
{
	CheckCancel();

	auto is = InputStream::Open(uri2, mutex);
	is->SetHandler(this);

	std::unique_lock lock{mutex};
	while (true) {
		if (cancel)
			throw StopDecoder();

		is->Update();
		if (is->IsReady()) {
			is->Check();
			return is;
		}

		cond.wait(lock);
	}
}

size_t
GetChromaprintCommand::Read(InputStream &is,
			    std::span<std::byte> dest) noexcept
{
	/* overriding ChromaprintDecoderClient's implementation to
	   make it cancellable */

	if (dest.empty())
		return 0;

	std::unique_lock lock{mutex};

	while (true) {
		if (cancel)
			return 0;

		if (is.IsAvailable())
			break;

		cond.wait(lock);
	}

	try {
		return is.Read(lock, dest);
	} catch (...) {
		ChromaprintDecoderClient::error = std::current_exception();
		return 0;
	}
}

#ifdef ENABLE_DATABASE

/**
 * Look up the song in the database.
 *
 * @return the song (with an absolute "real" URI) or std::nullopt if
 * it is not in the database
 */
static std::optional<DetachedSong>
LookupDatabaseSong(const Client &client, std::string_view uri)
{
	const auto *db = client.GetDatabase();
	if (db == nullptr)
		return std::nullopt;

	try {
		return DatabaseDetachSong(*db, client.GetStorage(), uri);
	} catch (const DatabaseError &e) {
		if (e.GetCode() == DatabaseErrorCode::NOT_FOUND)
			return std::nullopt;

		throw;
	}
}

#endif

CommandResult
handle_getfingerprint(Client &client, Request args, Response &)
{
	const char *_uri = args.front();

	auto lu = LocateUri(UriPluginKind::INPUT, _uri, &client
#ifdef ENABLE_DATABASE
			    , nullptr
#endif
			    );

	std::string uri{lu.canonical_uri};
	SongTime start_time = SongTime::zero(), end_time = SongTime::zero();

	switch (lu.type) {
	case LocatedUri::Type::ABSOLUTE:
		break;

	case LocatedUri::Type::PATH:
		break;

	case LocatedUri::Type::RELATIVE:
#ifdef ENABLE_DATABASE
		{
			const auto *storage = client.GetStorage();
			if (storage == nullptr)
				throw ProtocolError(ACK_ERROR_NO_EXIST, "No database");

			if (const auto song = LookupDatabaseSong(client, lu.canonical_uri)) {
				/* this may be a "virtual" song (e.g. a CUE
				   track) which refers to a range of another
				   file */
				uri = song->GetRealURI();
				start_time = song->GetStartTime();
				end_time = song->GetEndTime();

				if (PathTraitsUTF8::IsAbsolute(uri.c_str()))
					lu.path = AllocatedPath::FromUTF8Throw(uri);
				else if (!UriHasScheme(uri))
					throw ProtocolError(ACK_ERROR_NO_EXIST, "No such song");
				break;
			}

			lu.path = storage->MapFS(lu.canonical_uri);
			if (lu.path.IsNull()) {
				uri = storage->MapUTF8(lu.canonical_uri);
				if (!UriHasScheme(uri))
					throw ProtocolError(ACK_ERROR_NO_EXIST, "No such song");
			}
		}
#else
		throw ProtocolError(ACK_ERROR_NO_EXIST, "No database");
#endif
	}


	auto cmd = std::make_unique<GetChromaprintCommand>(client,
							   std::move(uri),
							   std::move(lu.path),
							   start_time, end_time);
	cmd->Start();
	client.SetBackgroundCommand(std::move(cmd));
	return CommandResult::BACKGROUND;
}
