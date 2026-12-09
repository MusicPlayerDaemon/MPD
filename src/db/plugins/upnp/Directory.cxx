// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "Directory.hxx"
#include "lib/expat/ExpatParser.hxx"
#include "Tags.hxx"
#include "tag/Builder.hxx"
#include "tag/Table.hxx"
#include "protocol/FixString.hxx"
#include "util/AllocatedArray.hxx" // for the FixTagString() return value
#include "util/CNumberParser.hxx"

#include <algorithm>
#include <string>

#include <string.h>

using std::string_view_literals::operator""sv;

/* this destructor exists here just so it won't get inlined */
UPnPDirContent::~UPnPDirContent() = default;

[[gnu::pure]]
static UPnPDirObject::ItemClass
ParseItemClass(std::string_view name) noexcept
{
	if (name == "object.item.audioItem.musicTrack"sv)
		return UPnPDirObject::ItemClass::MUSIC;
	else if (name == "object.item.playlistItem"sv)
		return UPnPDirObject::ItemClass::PLAYLIST;
	else
		return UPnPDirObject::ItemClass::UNKNOWN;
}

[[gnu::pure]]
static SignedSongTime
ParseDuration(const char *duration) noexcept
{
	char *endptr;

	int hours = ParseInt(duration, &endptr);
	if (endptr == duration || *endptr != ':')
		return SignedSongTime::Negative();

	duration = endptr + 1;
	unsigned minutes = ParseUnsigned(duration, &endptr);
	if (endptr == duration || *endptr != ':')
		return SignedSongTime::Negative();

	duration = endptr + 1;
	double seconds = ParseDouble(duration, &endptr);
	if (endptr == duration || *endptr != 0 || seconds < 0.0)
		return SignedSongTime::Negative();

	return SignedSongTime::FromS((((hours * 60) + minutes) * 60) + seconds);
}

/**
 * Transform titles to turn '/' into '_' to make them acceptable path
 * elements. There is a very slight risk of collision in doing
 * this. Twonky returns directory names (titles) like 'Artist/Album'.
 *
 * Control characters (e.g. newlines) are replaced with spaces,
 * because they would break the MPD protocol.
 */
[[gnu::pure]]
static std::string &&
TitleToPathSegment(std::string &&s) noexcept
{
	std::replace(s.begin(), s.end(), '/', '_');

	if (const auto fixed = FixStringUTF8(s); fixed != nullptr)
		s.assign(fixed.data(), fixed.size());

	return std::move(s);
}

/**
 * An XML parser which builds directory contents from DIDL lite input.
 */
class UPnPDirParser final : public CommonExpatParser {
	UPnPDirContent &directory;

	enum {
		NONE,
		RES,
		CLASS,
	} state;

	/**
	 * If not equal to #TAG_NUM_OF_ITEM_TYPES, then we're
	 * currently reading an element containing a tag value.  The
	 * value is being constructed in #value.
	 */
	TagType tag_type;

	/**
	 * The text inside the current element.
	 */
	std::string value;

	UPnPDirObject object;
	TagBuilder tag;

public:
	explicit UPnPDirParser(UPnPDirContent &_directory)
		:directory(_directory),
		 state(NONE),
		 tag_type(TAG_NUM_OF_ITEM_TYPES)
	{
		object.Clear();
	}

protected:
	void StartElement(const XML_Char *name, const XML_Char **attrs) override
	{
		if (object.type != UPnPDirObject::Type::UNKNOWN &&
		    tag_type == TAG_NUM_OF_ITEM_TYPES) {
			tag_type = tag_table_lookup(upnp_tags, name);
			if (tag_type != TAG_NUM_OF_ITEM_TYPES)
				return;
		} else {
			assert(tag_type == TAG_NUM_OF_ITEM_TYPES);
		}

		switch (name[0]) {
		case 'c':
			if (!strcmp(name, "container")) {
				object.Clear();
				tag.Clear();
				object.type = UPnPDirObject::Type::CONTAINER;

				const char *id = GetAttribute(attrs, "id");
				if (id != nullptr)
					object.id = id;

				const char *pid = GetAttribute(attrs, "parentID");
				if (pid != nullptr)
					object.parent_id = pid;
			}
			break;

		case 'i':
			if (!strcmp(name, "item")) {
				object.Clear();
				tag.Clear();
				object.type = UPnPDirObject::Type::ITEM;

				const char *id = GetAttribute(attrs, "id");
				if (id != nullptr)
					object.id = id;

				const char *pid = GetAttribute(attrs, "parentID");
				if (pid != nullptr)
					object.parent_id = pid;
			}
			break;

		case 'r':
			/* use only the first <res>, which is the primary
			   resource; others are often transcoded variants */
			if (!strcmp(name, "res") && object.url.empty()) {
				// <res protocolInfo="http-get:*:audio/mpeg:*" size="5171496"
				// bitrate="24576" duration="00:03:35" sampleFrequency="44100"
				// nrAudioChannels="2">

				const char *duration =
					GetAttribute(attrs, "duration");
				if (duration != nullptr)
					tag.SetDuration(ParseDuration(duration));

				state = RES;
			}

			break;

		case 'u':
			if (strcmp(name, "upnp:class") == 0)
				state = CLASS;
		}
	}

	void EndElement(const XML_Char *name) override
	{
		if (tag_type != TAG_NUM_OF_ITEM_TYPES) {
			assert(object.type != UPnPDirObject::Type::UNKNOWN);

			tag.AddItem(tag_type, value);

			if (tag_type == TAG_TITLE)
				object.name = TitleToPathSegment(std::move(value));

			value = {};
			tag_type = TAG_NUM_OF_ITEM_TYPES;
			return;
		}

		if (state == CLASS) {
			object.item_class = ParseItemClass(value);
			value = {};
		}

		if ((!strcmp(name, "container") || !strcmp(name, "item")) &&
		    object.Check()) {
			tag.Commit(object.tag);
			directory.objects.emplace_back(std::move(object));
		}

		state = NONE;
	}

	void CharacterData(std::string_view s) override
	{
		if (tag_type != TAG_NUM_OF_ITEM_TYPES) {
			assert(object.type != UPnPDirObject::Type::UNKNOWN);

			value.append(s);
			return;
		}

		switch (state) {
		case NONE:
			break;

		case RES:
			object.url.append(s);
			break;

		case CLASS:
			value.append(s);
			break;
		}
	}
};

void
UPnPDirContent::Parse(std::string_view input)
{
	UPnPDirParser parser(*this);
	parser.Parse(input, true);
}
