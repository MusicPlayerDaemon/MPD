// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "db/plugins/simple/DatabaseSave.hxx"
#include "db/plugins/simple/Directory.hxx"
#include "db/plugins/simple/ExportedSong.hxx"
#include "io/LineReader.hxx"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <string_view>

class StringLineReader final : public LineReader {
	std::string buffer;
	std::size_t position = 0;

public:
	explicit StringLineReader(std::string_view _buffer) noexcept
		:buffer(_buffer) {}

	char *ReadLine() noexcept override {
		if (position >= buffer.size())
			return nullptr;

		char *line = buffer.data() + position;
		const auto newline = buffer.find('\n', position);
		if (newline == buffer.npos) {
			position = buffer.size();
		} else {
			buffer[newline] = 0;
			position = newline + 1;
		}

		return line;
	}
};

static void
Load(std::string_view text)
{
	Directory root{{}, nullptr};
	StringLineReader reader{text};
	db_load_internal(reader, root, true);
}

static constexpr std::string_view header =
	"info_begin\n"
	"format: 2\n"
	"info_end\n";

static constexpr std::string_view body =
	"song_begin: a.mp3\n"
	"Title: A\n"
	"song_end\n"
	"directory: sub\n"
	"begin: sub\n"
	"song_begin: b.mp3\n"
	"Title: B\n"
	"song_end\n"
	"end: sub\n";

TEST(DatabaseLoad, Complete)
{
	EXPECT_NO_THROW(Load(std::string{header} + std::string{body}));
}

TEST(DatabaseLoad, TruncatedRoot)
{
	/* the root directory has no "end:" line, so the end of file
	   after a complete song is not an error */
	EXPECT_NO_THROW(Load(std::string{header} +
			     "song_begin: a.mp3\n"
			     "song_end\n"));
}

TEST(DatabaseLoad, TruncatedSong)
{
	EXPECT_THROW(Load(std::string{header} +
			  "song_begin: a.mp3\n"
			  "Title: A\n"),
		     std::runtime_error);
}

TEST(DatabaseLoad, TruncatedSubdirectory)
{
	EXPECT_THROW(Load(std::string{header} +
			  "directory: sub\n"
			  "begin: sub\n"
			  "song_begin: b.mp3\n"
			  "song_end\n"),
		     std::runtime_error);
}

TEST(DatabaseLoad, ContainerExport)
{
	const std::string data =
		std::string{header} +
		"song_begin: plain.flac\n"
		"song_end\n"
		"directory: disc.iso\n"
		"type: container\n"
		"begin: disc.iso\n"
		"song_begin: track01.iso\n"
		"song_end\n"
		"end: disc.iso\n"
		"directory: data.iso\n"
		"type: archive\n"
		"begin: data.iso\n"
		"song_begin: track01.flac\n"
		"song_end\n"
		"end: data.iso\n"
		"directory: album.cue\n"
		"type: playlist\n"
		"begin: album.cue\n"
		"song_begin: track0001\n"
		"song_end\n"
		"end: album.cue\n";

	Directory root{{}, nullptr};
	StringLineReader reader{data};
	ASSERT_NO_THROW(db_load_internal(reader, root, true));

	ASSERT_FALSE(root.songs.empty());
	EXPECT_FALSE(root.songs.front().Export().in_container);

	const Directory *cont = nullptr, *arch = nullptr, *pl = nullptr;
	for (const auto &child : root.children) {
		if (child.GetName() == "disc.iso")
			cont = &child;
		else if (child.GetName() == "data.iso")
			arch = &child;
		else if (child.GetName() == "album.cue")
			pl = &child;
	}

	ASSERT_NE(cont, nullptr);
	ASSERT_FALSE(cont->songs.empty());
	EXPECT_EQ(cont->device, DEVICE_CONTAINER);
	EXPECT_TRUE(cont->songs.front().Export().in_container);

	ASSERT_NE(arch, nullptr);
	ASSERT_FALSE(arch->songs.empty());
	EXPECT_EQ(arch->device, DEVICE_INARCHIVE);
	EXPECT_FALSE(arch->songs.front().Export().in_container);

	ASSERT_NE(pl, nullptr);
	ASSERT_FALSE(pl->songs.empty());
	EXPECT_EQ(pl->device, DEVICE_PLAYLIST);
	EXPECT_FALSE(pl->songs.front().Export().in_container);
}
