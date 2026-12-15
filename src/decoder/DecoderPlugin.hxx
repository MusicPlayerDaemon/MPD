// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#ifndef MPD_DECODER_PLUGIN_HXX
#define MPD_DECODER_PLUGIN_HXX

#include <cstddef>
#include <forward_list>  // IWYU pragma: export
#include <set>
#include <span>
#include <string>
#include <string_view>

struct ConfigBlock;
class InputStream;
class TagHandler;
class Path;
class DecoderClient;
class DetachedSong;

struct DecoderPlugin {
	const char *name;

	/**
	 * Initialize the decoder plugin.  Optional method.
	 *
	 * @param param a configuration block for this plugin, or nullptr
	 * if none is configured
	 * @return true if the plugin was initialized successfully,
	 * false if the plugin is not available
	 */
	bool (*init)(const ConfigBlock &block) = nullptr;

	/**
	 * Deinitialize a decoder plugin which was initialized
	 * successfully.  Optional method.
	 */
	void (*finish)() noexcept = nullptr;

	/**
	 * Return a set of supported filename suffixes.  Use this
	 * instead of #suffixes if the supported suffixes can only be
	 * determined at runtime.
	 */
	std::set<std::string, std::less<>> (*suffixes_function)() noexcept = nullptr;

	/**
	 * Return a set of supported protocols.
	 */
	std::set<std::string, std::less<>> (*protocols)() noexcept = nullptr;

	/**
	 * Decode an URI with a protocol listed in protocols().
	 */
	void (*uri_decode)(DecoderClient &client, const char *uri) = nullptr;

	/**
	 * Decode a stream (data read from an #InputStream object).
	 *
	 * Either implement this method or memory_decode() or
	 * file_decode().  If possible, it is recommended to implement
	 * this method, because it is more versatile.
	 */
	void (*stream_decode)(DecoderClient &client, InputStream &is) = nullptr;

	/**
	 * Decode a local file.
	 *
	 * Either implement this method or stream_decode().
	 */
	void (*file_decode)(DecoderClient &client, Path path_fs) = nullptr;

	/**
	 * Decode a file which has been loaded into memory.  This is
	 * used instead of stream_decode() for libraries which need
	 * the whole file at once; the decoder core reads the
	 * #InputStream into a buffer.
	 *
	 * @param suffix the filename suffix of the URI (may be empty)
	 */
	void (*memory_decode)(DecoderClient &client,
			      std::span<const std::byte> src,
			      std::string_view suffix) = nullptr;

	/**
         * Scan metadata of a file.
         *
	 * Throws on I/O error.
	 *
	 * @return false if the file was not recognized
	 */
	bool (*scan_file)(Path path_fs, TagHandler &handler) = nullptr;

	/**
	 * Scan metadata of a stream.
         *
	 * Throws on I/O error.
	 *
	 * @return false if the stream was not recognized
	 */
	bool (*scan_stream)(InputStream &is, TagHandler &handler) = nullptr;

	/**
	 * Scan metadata of a file which has been loaded into memory
	 * (see memory_decode()).
	 *
	 * @param suffix the filename suffix of the URI (may be empty)
	 * @return false if the file was not recognized
	 */
	bool (*scan_memory)(std::span<const std::byte> src,
			    std::string_view suffix,
			    TagHandler &handler) = nullptr;

	/**
	 * @brief Return a "virtual" filename for subtracks in
	 * container formats like flac
	 * @param path_fs full pathname for the file on fs
	 *
	 * @return an empty list if there are no multiple files
	 * a filename for every single track;
	 * do not include full pathname here, just the "virtual" file
	 */
	std::forward_list<DetachedSong> (*container_scan)(Path path_fs) = nullptr;

	/* last element in these arrays must always be a nullptr: */
	const char *const*suffixes = nullptr;
	const char *const*mime_types = nullptr;

	/**
	 * Initialize a decoder plugin.
	 *
	 * @param block a configuration block for this plugin
	 * @return true if the plugin was initialized successfully, false if
	 * the plugin is not available
	 */
	bool Init(const ConfigBlock &block) const {
		return init != nullptr
			? init(block)
			: true;
	}

	/**
	 * Deinitialize a decoder plugin which was initialized successfully.
	 */
	void Finish() const {
		if (finish != nullptr)
			finish();
	}

	/**
	 * Can this plugin decode an #InputStream (with stream_decode()
	 * or memory_decode())?
	 */
	bool SupportsStreamDecode() const noexcept {
		return stream_decode != nullptr || memory_decode != nullptr;
	}

	/**
	 * Decode a stream.
	 */
	void StreamDecode(DecoderClient &client, InputStream &is) const {
		stream_decode(client, is);
	}

	/**
	 * Decode a file which has been loaded into memory (see
	 * #DecoderMemory).
	 */
	void MemoryDecode(DecoderClient &client,
			  std::span<const std::byte> src,
			  std::string_view suffix) const {
		memory_decode(client, src, suffix);
	}

	/**
	 * Decode an URI which is supported (check SupportsUri()).
	 */
	void UriDecode(DecoderClient &client, const char *uri) const {
		uri_decode(client, uri);
	}

	/**
	 * Decode a file.
	 */
	template<typename P>
	void FileDecode(DecoderClient &client, P path_fs) const {
		file_decode(client, path_fs);
	}

	/**
	 * Read the tag of a file.
	 */
	template<typename P>
	bool ScanFile(P path_fs, TagHandler &handler) const {
		return scan_file != nullptr
			? scan_file(path_fs, handler)
			: false;
	}

	/**
	 * Can this plugin scan an #InputStream (with scan_stream() or
	 * scan_memory())?
	 */
	bool SupportsScanStream() const noexcept {
		return scan_stream != nullptr || scan_memory != nullptr;
	}

	/**
	 * Read the tag of a stream.
	 */
	bool ScanStream(InputStream &is, TagHandler &handler) const {
		return scan_stream != nullptr
			? scan_stream(is, handler)
			: false;
	}

	/**
	 * Read the tag of a file which has been loaded into memory
	 * (see #DecoderMemory).
	 */
	bool ScanMemory(std::span<const std::byte> src,
			std::string_view suffix,
			TagHandler &handler) const {
		return scan_memory != nullptr
			? scan_memory(src, suffix, handler)
			: false;
	}

	[[gnu::pure]]
	bool SupportsUri(std::string_view uri) const noexcept;

	/**
	 * Does the plugin announce the specified file name suffix?
	 */
	[[gnu::pure]]
	bool SupportsSuffix(std::string_view suffix) const noexcept;

	/**
	 * Does the plugin announce the specified MIME type?
	 */
	[[gnu::pure]]
	bool SupportsMimeType(std::string_view mime_type) const noexcept;

	bool SupportsContainerSuffix(std::string_view suffix) const noexcept {
		return container_scan != nullptr && SupportsSuffix(suffix);
	}
};

#endif
