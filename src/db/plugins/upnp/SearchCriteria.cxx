// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "SearchCriteria.hxx"
#include "Tags.hxx"
#include "song/Filter.hxx"
#include "song/TagSongFilter.hxx"
#include "tag/Table.hxx"

#include <algorithm>

/**
 * Double-quote a string, adding internal backslash escaping.
 */
static void
dquote(std::string &out, const char *in) noexcept
{
	out.push_back('"');

	for (; *in != 0; ++in) {
		switch(*in) {
		case '\\':
		case '"':
			out.push_back('\\');
			break;
		}

		out.push_back(*in);
	}

	out.push_back('"');
}

/**
 * Determine the UPnP operator for the given filter.  The results are
 * filtered by DatabaseSelection::Match() later, so the criterion may
 * be broader than the filter, but not narrower.
 *
 * @return the operator or nullptr if the filter cannot be expressed
 */
[[gnu::pure]]
static const char *
GetOperator(const StringFilter &filter) noexcept
{
	if (filter.IsNegated() || filter.IsRegex())
		return nullptr;

	if (filter.GetPosition() == StringFilter::Position::FULL &&
	    !filter.GetFoldCase())
		return " = ";

	/* UPnP has no "starts with" operator, and its comparisons
	   may be case-sensitive */
	return " contains ";
}

std::string
BuildSearchCriteria(const SongFilter &filter,
		    const std::forward_list<std::string> &searchcaps)
{
	std::string cond;
	for (const auto &item : filter.GetItems()) {
		if (auto t = dynamic_cast<const TagSongFilter *>(item.get())) {
			const char *const op = GetOperator(t->GetFilter());
			if (op == nullptr)
				continue;

			auto tag = t->GetTagType();
			if (tag == TAG_NUM_OF_ITEM_TYPES) {
				if (!cond.empty()) {
					cond += " and ";
				}
				cond += '(';
				bool first(true);
				const auto append = [&](std::string_view property){
					if (first)
						first = false;
					else
						cond += " or ";
					cond += property;
					cond += op;
					dquote(cond, t->GetValue().c_str());
				};

				if (std::find(searchcaps.begin(), searchcaps.end(), "*") != searchcaps.end()) {
					/* the server can search all
					   properties; "*" is not a
					   property name, so use the text
					   properties we know */
					for (const auto *i = upnp_tags; i->name != nullptr; ++i)
						if (i->type != TAG_TRACK)
							append(i->name);
				} else {
					for (const auto &cap : searchcaps)
						append(cap);
				}

				cond += ')';
				continue;
			}

			if (tag == TAG_ALBUM_ARTIST)
				tag = TAG_ARTIST;

			const char *name = tag_table_lookup(upnp_tags, tag);
			if (name == nullptr)
				continue;

			if (!cond.empty()) {
				cond += " and ";
			}
			cond += name;
			cond += op;
			dquote(cond, t->GetValue().c_str());
		}

		// TODO: support other ISongFilter implementations
	}

	if (cond.empty())
		/* no filter could be expressed; "*" matches
		   everything, and DatabaseSelection::Match() filters
		   the results */
		cond = "*";

	return cond;
}
