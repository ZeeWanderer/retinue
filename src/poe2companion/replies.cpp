module;
#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	namespace
	{
		bool accepts(InboxEntry const& row, ReplyGroup group, unsigned index)
		{
			if (group == ReplyGroup::quick) return !row.outgoing() || index == 3;
			return row.outgoing() == (group == ReplyGroup::outgoing);
		}
	} // namespace

	void Model::edit_reply(ReplyGroup group, unsigned index)
	{
		if (!can_edit()) return;
		auto& lines = files.settings.replies.entries(group);
		if (index > lines.size() || index >= 8 || (index == lines.size() && group == ReplyGroup::quick)) return;
		preferences.reply = group;
		preferences.reply_row = index;
		preferences.confirm_remove = false;
		reset_preference_fields();
	}

	void Model::save_reply(ReplyChange change)
	{
		if (!preferences.reply_row) return;
		if (change == ReplyChange::cancel)
		{
			preferences.committing.reset();
			preferences.confirm_remove = false;
			preferences.reply_row.reset();
			return reset_preference_fields();
		}
		auto group = preferences.reply;
		auto index = *preferences.reply_row;
		auto next = files.settings;
		auto& lines = next.replies.entries(group);
		if (change == ReplyChange::remove)
		{
			if (group == ReplyGroup::quick || index >= lines.size()) return;
			if (!std::exchange(preferences.confirm_remove, true)) return;
			lines.erase(lines.begin() + index);
		}
		else if (change == ReplyChange::restore)
		{
			if (group != ReplyGroup::quick || index >= lines.size()) return;
			static const Replies defaults;
			reset_preference_fields();
			preferences.fields.try_emplace(reply_text, defaults.entries(group)[index]);
			return;
		}
		else if (change == ReplyChange::save)
		{
			auto value = text(reply_text);
			if (index == lines.size()) lines.push_back(std::move(value));
			else if (index < lines.size()) lines[index] = std::move(value);
			else return;
			if (!next.replies.valid())
			{
				status = "Use one line of 1 to 256 characters";
				return;
			}
		}
		commit_preferences(std::move(next), {PreferenceWrite::replies});
	}

	Offer const* Model::reply_example(ReplyGroup group, unsigned index) const
	{
		if (!selected || *selected >= offers.size()) return nullptr;
		auto& row = offers[*selected];
		return accepts(row, group, index) ? &row.offer : nullptr;
	}

	void Model::send_reply(unsigned id, ReplyGroup group, unsigned index)
	{
		auto row = std::ranges::find(offers, id, &InboxEntry::id);
		if (row == offers.end() || row->outgoing() != outgoing_tab) return;
		auto& lines = files.settings.replies.entries(group);
		if (index >= lines.size() || !accepts(*row, group, index)) return;
		selected = unsigned(row - offers.begin());
		copy = "@" + row->offer.player + " " + expand_reply(row->offer, lines[index]);
		feedback.emplace("Reply copied", Clock::now() + std::chrono::seconds(2));
	}

	std::string Model::expand_reply(Offer const& o, std::string_view rest) const
	{
		// Expand the template once. A whisper containing braces is just text.
		auto lookup = [&](std::string_view key) -> std::optional<std::string_view>
		{
			if (key == "trader") return o.player;
			if (key == "itemname") return o.item;
			if (key == "price") return o.price;
			if (key == "area") return area_name;
			if (key == "player") return player_name;
			return {};
		};
		std::string result;
		while (!rest.empty())
		{
			auto start = rest.find('{');
			result += rest.substr(0, start);
			if (start == rest.npos) break;
			rest.remove_prefix(start + 1);
			auto end = rest.find('}');
			if (auto value = lookup(rest.substr(0, end)); end != rest.npos && value)
			{
				result += value->empty() ? "N/A" : *value;
				rest.remove_prefix(end + 1);
			}
			else result += '{';
		}
		return result;
	}
} // namespace retinue::poe2::companion
