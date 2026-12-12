// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "config.h"
#include "Main.hxx"
#include "Instance.hxx"
#include "CommandLine.hxx"
#include "PlaylistDirectory.hxx"
#include "PlaylistFile.hxx"
#include "MusicChunk.hxx"
#include "StateFile.hxx"
#include "Listen.hxx"
#include "client/Config.hxx"
#include "client/List.hxx"
#include "client/Listener.hxx"
#include "command/AllCommands.hxx"
#include "Partition.hxx"
#include "output/Control.hxx"
#include "tag/Config.hxx"
#include "protocol/IdleFlags.hxx"
#include "Log.hxx"
#include "LogInit.hxx"
#include "input/Init.hxx"
#include "input/cache/Config.hxx"
#include "input/cache/Manager.hxx"
#include "event/Loop.hxx"
#include "event/Call.hxx"
#include "fs/AllocatedPath.hxx"
#include "fs/Config.hxx"
#include "fs/glue/CheckFile.hxx" // for CheckDirectoryReadable()
#include "playlist/PlaylistRegistry.hxx"
#include "zeroconf/Glue.hxx"
#include "decoder/DecoderList.hxx"
#include "pcm/Convert.hxx"
#include "unix/SignalHandlers.hxx"
#include "thread/Slack.hxx"
#include "net/Init.hxx"
#include "lib/icu/Init.hxx"
#include "lib/fmt/RuntimeError.hxx"
#include "config/Check.hxx"
#include "config/Data.hxx"
#include "config/Param.hxx"
#include "config/Defaults.hxx"
#include "config/Option.hxx"
#include "config/Domain.hxx"
#include "config/Parser.hxx"
#include "config/PartitionConfig.hxx"
#include "util/ScopeExit.hxx"

#ifdef __linux__
#include "io/linux/ProcStatus.hxx"
#endif

#include "db/Features.hxx" // for ENABLE_DATABASE
#ifdef ENABLE_DATABASE
#include "db/update/Service.hxx"
#include "db/Configured.hxx"
#include "db/DatabasePlugin.hxx"
#include "db/plugins/simple/SimpleDatabasePlugin.hxx"
#include "storage/Configured.hxx"
#include "storage/CompositeStorage.hxx"
#ifdef ENABLE_INOTIFY
#include "db/update/InotifyUpdate.hxx"
#endif
#endif

#ifdef ENABLE_NEIGHBOR_PLUGINS
#include "neighbor/Glue.hxx"
#endif

#ifdef ENABLE_SQLITE
#include "sticker/Database.hxx"
#endif

#include "archive/Features.h" // for ENABLE_ARCHIVE
#ifdef ENABLE_ARCHIVE
#include "archive/ArchiveList.hxx"
#endif

#ifdef ANDROID
#include "android/Environment.hxx"
#include "android/Context.hxx"
#include "android/LogListener.hxx"
#include "android/AudioFocus.hxx"
#include "android/Bridge.hxx"
#include "config/File.hxx"
#include "fs/FileSystem.hxx"
#endif

#ifdef ENABLE_DBUS
#include "lib/dbus/Init.hxx"
#endif

#ifdef ENABLE_SYSTEMD_DAEMON
#include <systemd/sd-daemon.h>
#endif

#include <climits>
#include <set>
#include <span>
#include <vector>

#ifndef ANDROID
#include <clocale>
#endif

#ifndef _WIN32
#include <unistd.h> // for geteuid()
#else
#include <tchar.h>
#endif

#ifdef ANDROID
Context *context;
LogListener *logListener;
AudioFocus *audio_focus;
#endif

Instance *global_instance;

#ifndef _WIN32

static void
CheckUserGroup(const ConfigData &config)
{
	if ((config.GetParam(ConfigOption::USER) != nullptr ||
	     config.GetParam(ConfigOption::GROUP) != nullptr) &&
	    geteuid() == 0)
		throw std::runtime_error{"The settings \"user\" and \"group\" have been removed; "
					 "please launch MPD as an unprivileged user"};
}

#endif

static void
glue_mapper_init(Instance &instance, const ConfigData &config)
{
	auto playlist_directory = config.GetPath(ConfigOption::PLAYLIST_DIR);

#ifdef ANDROID
	/* if there is no explicit configuration, store playlists in
	   "/sdcard/Android/data/org.musicpd/files/playlists" */
	if (playlist_directory.IsNull())
		playlist_directory = context->GetExternalFilesDir(Java::GetEnv(),
								  "playlists");
#endif

	if (playlist_directory != nullptr) {
		CheckDirectoryReadable(playlist_directory);
		instance.stored_playlists = std::make_unique<PlaylistDirectory>(std::move(playlist_directory));
	}
}

#ifdef ENABLE_DATABASE

static void
InitStorage(Instance &instance, EventLoop &event_loop,
	    const ConfigData &config)
{
	auto storage = CreateConfiguredStorage(config, event_loop);
	if (storage == nullptr)
		return;

	auto *composite = new CompositeStorage();
	instance.storage = composite;
	composite->Mount("", std::move(storage));
}

/**
 * Returns the database.  If this function returns false, this has not
 * succeeded, and the caller should create the database after
 * initialization has finished.
 */
static bool
glue_db_init_and_load(Instance &instance, const ConfigData &config)
{
	auto db = CreateConfiguredDatabase(config, instance.event_loop,
					   instance.io_thread.GetEventLoop(),
					   instance);
	if (!db)
		return true;

	if (db->GetPlugin().RequireStorage()) {
		InitStorage(instance, instance.io_thread.GetEventLoop(),
			    config);

		if (instance.storage == nullptr) {
			LogNotice(config_domain,
				  "Found database setting without "
				  "music_directory - disabling database");
			return true;
		}
	} else {
		if (IsStorageConfigured(config))
			LogNotice(config_domain,
				  "Ignoring the storage configuration "
				  "because the database does not need it");
	}

	try {
		db->Open();
	} catch (...) {
		std::throw_with_nested(std::runtime_error("Failed to open database plugin"));
	}

	instance.database = std::move(db);

	auto *sdb = dynamic_cast<SimpleDatabase *>(instance.database.get());
	if (sdb == nullptr)
		return true;

	instance.update = new UpdateService(config,
					    instance.event_loop, *sdb,
					    static_cast<CompositeStorage &>(*instance.storage),
					    instance);

	/* run database update after daemonization? */
	return sdb->FileExists();
}

static bool
InitDatabaseAndStorage(Instance &instance, const ConfigData &config)
{
	const bool create_db = !glue_db_init_and_load(instance, config);
	return create_db;
}

#endif

#ifdef ENABLE_SQLITE

/**
 * Configure and initialize the sticker subsystem.
 */
static std::unique_ptr<StickerDatabase>
LoadStickerDatabase(const ConfigData &config)
{
	auto sticker_file = config.GetPath(ConfigOption::STICKER_FILE);
	if (sticker_file.IsNull())
		return nullptr;

	return std::make_unique<StickerDatabase>(std::move(sticker_file));
}

#endif

struct ConfiguredPartitionState {
	Partition &partition;
	AllocatedPath path;
};

/**
 * The temporary file FileOutputStream::Commit() renames to #path
 * when O_TMPFILE is unavailable.
 */
static AllocatedPath
GetStateFileTempPath(Path path) noexcept
{
#ifdef _WIN32
	return path.WithSuffix(_T(".tmp"));
#else
	return path + ".tmp";
#endif
}

/**
 * Reject state files that are configured twice, or that are another
 * state file's temporary file.  Temporary files shared only by
 * writers are allowed, because all state files are written
 * sequentially.
 */
static void
CheckStateFilePaths(std::span<const Path> paths)
{
	std::set<PathTraitsFS::string> final_paths;
	for (const auto path : paths)
		if (!final_paths.emplace(path.c_str()).second)
			throw FmtRuntimeError("State file {:?} is used by more than one partition",
					      path.ToUTF8());

	for (const auto path : paths) {
		const auto tmp_path = GetStateFileTempPath(path);
		const PathTraitsFS::string tmp{tmp_path.c_str()};
		if (tmp != path.c_str() && final_paths.contains(tmp))
			throw FmtRuntimeError("State file {:?} is the temporary file of state file {:?}",
					      tmp_path.ToUTF8(), path.ToUTF8());
	}
}

static void
glue_state_file_init(Instance &instance, const ConfigData &raw_config,
		     std::span<ConfiguredPartitionState> partition_states)
{
	const StateFileConfig config(raw_config);

	std::vector<Path> paths;
	if (config.IsEnabled())
		paths.emplace_back(config.path);
	for (const auto &state : partition_states)
		paths.emplace_back(state.path);
	CheckStateFilePaths(paths);

	if (config.IsEnabled()) {
		instance.state_file = std::make_unique<StateFile>(StateFileConfig(config),
								 instance.partitions.front(),
								 instance.event_loop, true);
		instance.state_file->Read();
	}

	for (auto &[partition, path] : partition_states) {
		auto partition_config = config;
		partition_config.path = std::move(path);
		partition.state_file = std::make_unique<StateFile>(std::move(partition_config),
								  partition, instance.event_loop, false);
		partition.state_file->Read();
	}
}

/**
 * Initialize the decoder and player core, including the music pipe.
 */
static void
initialize_decoder_and_player(Instance &instance,
			      const ConfigData &config,
			      const PartitionConfig &partition_config)
{
	instance.partitions.emplace_back(instance,
					 "default",
					 partition_config);
	auto &partition = instance.partitions.back();

	partition.replay_gain_mode = config.With(ConfigOption::REPLAYGAIN, [](const char *s){
		return s != nullptr
			? FromString(s)
			: ReplayGainMode::OFF;
	});
}

inline void
Instance::BeginShutdownUpdate() noexcept
{
#ifdef ENABLE_DATABASE
#ifdef ENABLE_INOTIFY
	inotify_update.reset();
#endif

	if (update != nullptr)
		update->CancelAllAsync();
#endif
}

inline void
Instance::BeginShutdownPartitions() noexcept
{
	for (auto &partition : partitions) {
		partition.BeginShutdown();
	}
}

static inline void
MainConfigured(const CommandLineOptions &options,
	       const ConfigData &raw_config)
{
#ifndef ANDROID
	/* initialize locale */
	std::setlocale(LC_CTYPE,"");
	std::setlocale(LC_COLLATE, "");
#endif

	const ScopeIcuInit icu_init;
	const ScopeNetInit net_init;

#ifdef ENABLE_DBUS
	const ODBus::ScopeInit dbus_init;
#endif

	const PartitionConfig partition_config{raw_config};

#ifndef _WIN32
	CheckUserGroup(raw_config);
#endif

	TagLoadConfig(raw_config);

	log_init(raw_config, options.verbose, options.log_stderr);

	Instance instance{raw_config};
	global_instance = &instance;

#ifdef ANDROID
	AndroidControl android_control{instance};
#endif

#ifdef ENABLE_NEIGHBOR_PLUGINS
	instance.neighbors = std::make_unique<NeighborGlue>();
	instance.neighbors->Init(raw_config,
				 instance.io_thread.GetEventLoop(),
				 instance);

	if (instance.neighbors->IsEmpty())
		instance.neighbors.reset();
#endif

	const unsigned max_clients =
		raw_config.GetPositive(ConfigOption::MAX_CONN, 100);
	instance.client_list = std::make_unique<ClientList>(max_clients);

	const auto *input_cache_config = raw_config.GetBlock(ConfigBlockOption::INPUT_CACHE);
	if (input_cache_config != nullptr) {
		const InputCacheConfig c(*input_cache_config);
		instance.input_cache = std::make_unique<InputCacheManager>(c);
	}

	initialize_decoder_and_player(instance,
				      raw_config, partition_config);

	listen_global_init(raw_config, *instance.partitions.front().listener);

	ConfigureFS(raw_config);
	AtScopeExit() { DeinitFS(); };

	glue_mapper_init(instance, raw_config);

	spl_global_init(raw_config);
#ifdef ENABLE_ARCHIVE
	const ScopeArchivePluginsInit archive_plugins_init{raw_config};
#endif

	pcm_convert_global_init(raw_config);

	const ScopeDecoderPluginsInit decoder_plugins_init(raw_config);

#ifdef ENABLE_DATABASE
	const bool create_db = InitDatabaseAndStorage(instance, raw_config);
#endif

#ifdef ENABLE_SQLITE
	instance.sticker_database = LoadStickerDatabase(raw_config);
#endif

	command_init();

	instance.outputs.Configure(instance.io_thread.GetEventLoop(),
				   instance.rtio_thread.GetEventLoop(),
				   raw_config,
				   partition_config.player.replay_gain);

	instance.partitions.front().outputs.AcquireAll(instance.partitions.front().replay_gain_mode);

	for (auto &partition : instance.partitions) {
		partition.UpdateEffectiveReplayGainMode();
	}

	std::vector<ConfiguredPartitionState> partition_states;
	raw_config.WithEach(ConfigBlockOption::PARTITION, [&](const auto &block){
		const char *name = block.GetBlockValue("name");
		if (name == nullptr)
			throw std::runtime_error("Missing 'name'");

		if (instance.FindPartition(name) != nullptr)
			throw FmtRuntimeError("Duplicate partition name: {:?}", name);

		instance.partitions.emplace_back(name, instance.partitions.front());
		auto &partition = instance.partitions.back();
		if (const char *output_name = block.GetBlockValue("output")) {
			auto *output = instance.outputs.FindByName(output_name);
			if (output == nullptr)
				throw FmtRuntimeError("Unknown output {:?} for partition {:?}",
						      output_name, name);

			auto *owner = instance.FindOwningPartition(*output);
			if (owner != &instance.partitions.front())
				throw FmtRuntimeError("Output {:?} is assigned to more than one partition",
						      output_name);

			const bool enabled = output->IsEnabled();
			owner->outputs.ReleaseOwnership(*output);
			partition.outputs.AcquireOwnership(*output, enabled,
							   partition.replay_gain_mode);

			/* resolve "auto" for the new output */
			partition.UpdateEffectiveReplayGainMode();
		}

		auto state_path = block.GetPath("state_file");
		if (!state_path.IsNull())
			partition_states.emplace_back(partition, std::move(state_path));
	});

	client_manager_init(raw_config);
	const ScopeInputPluginsInit input_plugins_init(raw_config,
						       instance.io_thread.GetEventLoop());

	const ScopePlaylistPluginsInit playlist_plugins_init(raw_config);

#ifdef ENABLE_DBUS
	instance.inhibit_idle = raw_config.GetBool(ConfigOption::INHIBIT_IDLE, false);
#endif

#ifndef ANDROID
	setup_log_output();

	const ScopeSignalHandlersInit signal_handlers_init{instance};
#endif

	instance.io_thread.Start();
	instance.rtio_thread.Start();

#ifdef ENABLE_NEIGHBOR_PLUGINS
	if (instance.neighbors != nullptr)
		instance.neighbors->Open();

	AtScopeExit(&instance) {
		if (instance.neighbors != nullptr)
			instance.neighbors->Close();
	};
#endif

#ifdef HAVE_ZEROCONF
	std::unique_ptr<ZeroconfHelper> zeroconf;

	if (const unsigned port = instance.partitions.front().listener->GetEffectivePort();
	    port > 0) {
		try {
			auto &event_loop = instance.io_thread.GetEventLoop();
			BlockingCall(event_loop, [&](){
				zeroconf = ZeroconfInit(event_loop, raw_config, port);
			});
		} catch (...) {
			LogError(std::current_exception(),
				 "Zeroconf initialization failed");
		}
	} else {
		LogWarning(config_domain,
			   "No global port, disabling zeroconf");
	}

	AtScopeExit(&zeroconf, &instance) {
		if (zeroconf) {
			auto &event_loop = instance.io_thread.GetEventLoop();
			BlockingCall(event_loop, [&](){
				zeroconf.reset();
			});
		}
	};
#endif

#ifdef ENABLE_DATABASE
	if (create_db) {
		/* the database failed to load: recreate the
		   database */
		instance.update->Enqueue("", true);
	}
#endif

	glue_state_file_init(instance, raw_config, partition_states);

#ifdef ENABLE_DATABASE
	if (raw_config.GetBool(ConfigOption::AUTO_UPDATE, false)) {
#ifdef ENABLE_INOTIFY
		if (instance.storage != nullptr &&
		    instance.update != nullptr) {
			try {
				instance.inotify_update =
					mpd_inotify_init(instance.event_loop,
							 *instance.storage,
							 *instance.update,
							 raw_config.GetUnsigned(ConfigOption::AUTO_UPDATE_DEPTH,
										INT_MAX));
			} catch (...) {
				LogError(std::current_exception());
			}
		}
#else
		LogWarning(config_domain,
			   "inotify: auto_update was disabled. enable during compilation phase");
#endif
	}
#endif

	Check(raw_config);

	/* enable all audio outputs (if not already done by
	   playlist_state_restore() */
	for (auto &partition : instance.partitions)
		partition.pc.LockUpdateAudio();

#ifdef _WIN32
	win32_app_started();
#endif

	/* the MPD frontend does not care about timer slack; set it to
	   a huge value to allow the kernel to reduce CPU wakeups */
	SetThreadTimerSlack(std::chrono::milliseconds(100));

#ifdef ENABLE_SYSTEMD_DAEMON
	sd_notify(0, "READY=1");
#endif

	/* run the main loop */
	instance.event_loop.Run();

#ifdef _WIN32
	win32_app_stopping();
#endif

	/* cleanup */

	if (instance.state_file)
		instance.state_file->Write();
	for (auto &partition : instance.partitions)
		if (partition.state_file)
			partition.state_file->Write();

	instance.BeginShutdownUpdate();
	instance.BeginShutdownPartitions();
}

#ifdef ANDROID

/**
 * Wrapper for ReadConfigFile() which returns false if the file was
 * not found.
 */
static bool
TryReadConfigFile(ConfigData &config, Path path)
{
	if (!FileExists(path))
		return false;

	ReadConfigFile(config, path);
	return true;
}

static void
LoadConfigFile(JNIEnv *env, ConfigData &config)
{
	/* try loading mpd.conf from
	   "Android/data/org.musicpd/files/mpd.conf" (the app specific
	   data directory) */
	if (const auto dir = context->GetExternalFilesDir(env);
	    !dir.IsNull())
		TryReadConfigFile(config, dir / Path::FromFS("mpd.conf"));
}

void
AndroidMain(JNIEnv *env)
{
	CommandLineOptions options;
	ConfigData raw_config;

	LoadConfigFile(env, raw_config);

	MainConfigured(options, raw_config);
}

#else

static inline void
MainOrThrow(int argc, char *argv[])
{
	CommandLineOptions options;
	ConfigData raw_config;

	ParseCommandLine(argc, argv, options, raw_config);

	MainConfigured(options, raw_config);
}

int
mpd_main(int argc, char *argv[])
{
	MainOrThrow(argc, argv);
	return EXIT_SUCCESS;
}

int
main(int argc, char *argv[]) noexcept
try {
#ifdef __linux__
	if (ProcStatusThreads() > 1)
		/* threads created by libraries before main() can
		   cause all sorts of bugs that are difficult to
		   analyze; bail out quickly and refuse to run if we
		   detect such a thing */
		throw "Background threads were detected before MPD could initialize. This is likely caused by a misbehaving library. Aborting to prevent erroneous behavior. Please report.";
#endif

	AtScopeExit() { log_deinit(); };

#ifdef _WIN32
	return win32_main(argc, argv);
#else
	return mpd_main(argc, argv);
#endif
} catch (...) {
	LogError(std::current_exception());
	return EXIT_FAILURE;
}

#endif
