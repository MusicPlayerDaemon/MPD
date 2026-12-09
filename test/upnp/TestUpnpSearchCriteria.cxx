// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "db/plugins/upnp/SearchCriteria.hxx"
#include "song/Filter.hxx"
#include "lib/icu/Init.hxx"

#include <gtest/gtest.h>

#include <initializer_list>

class UpnpSearchCriteria : public ::testing::Test {
protected:
	void SetUp() override {
		IcuInit();
	}

	void TearDown() override {
		IcuFinish();
	}
};

static std::string
Build(std::initializer_list<const char *> args, bool fold_case=false,
      const std::forward_list<std::string> &searchcaps={"dc:title", "upnp:artist"})
{
	SongFilter filter;
	filter.Parse(std::span{args.begin(), args.size()}, fold_case);
	return BuildSearchCriteria(filter, searchcaps);
}

TEST_F(UpnpSearchCriteria, Find)
{
	EXPECT_EQ(Build({"artist", "A"}), R"(upnp:artist = "A")");
	EXPECT_EQ(Build({"artist", "A", "album", "B"}),
		  R"(upnp:artist = "A" and upnp:album = "B")");
}

TEST_F(UpnpSearchCriteria, Search)
{
	EXPECT_EQ(Build({"artist", "a"}, true), R"(upnp:artist contains "a")");
}

TEST_F(UpnpSearchCriteria, Position)
{
	/* case-sensitive "contains" and "starts_with" cannot be
	   expressed as an exact match */
	EXPECT_EQ(Build({"(artist contains \"a\")"}),
		  R"(upnp:artist contains "a")");
	EXPECT_EQ(Build({"(artist starts_with \"a\")"}),
		  R"(upnp:artist contains "a")");
}

TEST_F(UpnpSearchCriteria, Unsupported)
{
	/* filters which cannot be expressed are omitted; "*" matches
	   everything */
	EXPECT_EQ(Build({"(artist != \"A\")"}), "*");
	EXPECT_EQ(Build({"(artist =~ \"^A\")"}), "*");
	EXPECT_EQ(Build({"(modified-since \"2020-01-01T00:00:00Z\")"}), "*");
	EXPECT_EQ(Build({"(artist != \"A\")", "(album == \"B\")"}),
		  R"(upnp:album = "B")");
}

TEST_F(UpnpSearchCriteria, Any)
{
	EXPECT_EQ(Build({"any", "x"}, true),
		  R"((dc:title contains "x" or upnp:artist contains "x"))");

	/* "*" is not a property name */
	EXPECT_EQ(Build({"any", "x"}, true, {"*"}),
		  R"((upnp:artist contains "x" or upnp:album contains "x" or upnp:genre contains "x" or dc:title contains "x"))");
}

TEST_F(UpnpSearchCriteria, Quote)
{
	EXPECT_EQ(Build({"artist", R"(a"b\c)"}), R"(upnp:artist = "a\"b\\c")");
}
