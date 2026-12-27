module;

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.warframe.ui;

namespace retinue::warframe::ui
{
	namespace
	{
		constexpr std::string_view marker = "EQUIP FOR MISSION";
		constexpr std::array<std::string_view, 4> labels{"LITH ERA", "MESO ERA", "NEO ERA", "AXI ERA"};
		constexpr std::array<std::string_view, 4> eras{"lith", "meso", "neo", "axi"};

		Result<std::string_view> classify(Objects const& objects)
		{
			bool mission = false, requiem = false;
			unsigned mask = 0;
			for (auto& item : objects.items)
			{
				auto& text = *item.value;
				mission |= text.starts_with(marker);
				requiem |= text.starts_with("REQUIEM");
				for (unsigned i = 0; i < labels.size(); ++i)
					if (text.starts_with(labels[i])) mask |= 1u << i;
			}
			if (!mission) return fail(Errc::decode, "missing EQUIP FOR MISSION marker");
			if (mask == 15) return "all";
			if (!mask && requiem) return "requiem";
			if (std::has_single_bit(mask)) return eras[std::countr_zero(mask)];
			return fail(Errc::decode, "ambiguous relic era");
		}

		bool plausible(std::string& value)
		{
			auto first = value.find_first_not_of(" \n\t\r");
			if (first == value.npos) return false;
			value.erase(value.find_last_not_of(" \n\t\r") + 1);
			value.erase(0, first);
			if (value.size() < 3 || value.size() > 96) return false;
			bool letter = false;
			std::string lower;
			for (unsigned char c : value)
			{
				if (c < 32 || c > 126 || c == '<' || c == '>') return false;
				if (c >= 'A' && c <= 'Z') c += 32;
				letter |= c >= 'a' && c <= 'z';
				lower += char(c);
			}
			return letter && lower.substr(0, lower.find_last_not_of('.') + 1) != "loading";
		}
	} // namespace

	Result<Selection> Reader::selection(std::span<Movie const> movies) const
	{
		Result<Selection> result = fail(Errc::decode, "selection_movie: not loaded");
		for (auto& movie : movies)
		{
			if (movie.path != selection_path) continue;
			auto labels = text_objects(*this, movie, Query::labels, marker.size() + 1, 262144);
			if (!labels)
			{
				if (!result) result = std::unexpected(labels.error());
				continue;
			}
			auto era = classify(*labels);
			if (!era)
			{
				if (!result) result = std::unexpected(era.error());
				continue;
			}
			if (result && result->era != *era) return fail(Errc::decode, "conflicting selection movies");
			result = Selection{*era, movie.record, labels->scan};
		}
		return result;
	}

	Result<Rewards> Reader::rewards(std::span<Movie const> movies) const
	{
		Result<Rewards> result = fail(Errc::decode, "reward_movie: not loaded");
		for (auto& movie : movies)
		{
			if (movie.path != reward_path) continue;
			auto fields = text_objects(*this, movie, Query::rewards, 160, 5);
			if (!fields)
			{
				if (!result) result = std::unexpected(fields.error());
				continue;
			}
			Rewards ready{{}, movie.record, fields->scan};
			for (auto& f : fields->items)
			{
				if (!f.terminated || !f.value || !plausible(*f.value)) break;
				ready.names.push_back(std::move(*f.value));
			}
			if (ready.names.empty() || ready.names.size() > 4 || ready.names.size() != fields->items.size())
			{
				if (!result) result = fail(Errc::decode, "reward labels not ready");
				continue;
			}
			if (result && result->names != ready.names) return fail(Errc::decode, "conflicting reward movies");
			result = std::move(ready);
		}
		return result;
	}
} // namespace retinue::warframe::ui
