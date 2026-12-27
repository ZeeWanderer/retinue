module;

#include <array>
#include <bitset>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.warframe.combat;

namespace retinue::warframe::combat
{
	bool Snapshot::same_values(Snapshot const& other) const
	{
		if (native != other.native || mode != other.mode || counter != other.counter) return false;
		for (unsigned i = 0; i < slots; ++i)
			if (records[i].value != other.records[i].value) return false;
		return true;
	}

	Result<std::vector<Event>> Tracker::update(Snapshot current)
	{
		if (current.native != previous_.native || current.mode != previous_.mode)
			return fail(Errc::invalid, "HUD identity or display mode changed during recording");
		if (current.counter >= modulus || previous_.counter >= modulus)
			return fail(Errc::decode, "invalid combat counter");
		for (auto& record : current.records)
			if (record.value.sequence >= modulus) return fail(Errc::decode, "invalid combat sequence");

		auto count = (current.counter + modulus - previous_.counter) % modulus;
		for (unsigned i = 0; i < count; ++i) pending_.push_back({(previous_.counter + i) % modulus, next_++});

		// A counter can arrive before its label. Only unique, changed displays
		// that survive a second sample are evidence for this sequence generation.
		std::array<unsigned char, modulus> index{};
		for (unsigned i = 0; i < slots; ++i)
		{
			auto& v = current.records[i].value;
			if (v.text.empty()) continue;
			auto& slot = index[v.sequence];
			slot = slot ? slots + 1 : i + 1;
		}
		std::vector<Event> events;
		std::bitset<modulus> waiting;
		std::size_t left = 0;
		for (auto entry : pending_)
		{
			auto age = next_ - entry.ordinal;
			auto id = index[entry.sequence];
			auto gap = [&](std::string_view reason)
			{
				events.push_back({Event::Kind::gap, entry.ordinal, entry.sequence, reason});
				++counts_.gaps;
			};
			if (age >= modulus)
			{
				gap("sequence generation expired before a stable read");
				continue;
			}
			if (id && id <= slots)
			{
				unsigned i = id - 1;
				auto& v = current.records[i].value;
				if (v != previous_.records[i].value) entry.changed = true;
				else if (entry.changed)
				{
					events.push_back({Event::Kind::display, entry.ordinal, i});
					published_[i] = Published{entry.ordinal, v};
					++counts_.displays;
					continue;
				}
				else if (age > slots)
				{
					gap("record freshness could not be established");
					continue;
				}
			}
			else if (age > slots)
			{
				gap("no unique record within the display pool window");
				continue;
			}
			waiting.set(entry.sequence);
			pending_[left++] = entry;
		}
		pending_.resize(left);
		for (unsigned i = 0; i < slots; ++i)
		{
			auto& v = current.records[i].value;
			auto& prior = published_[i];
			if (!prior || waiting[v.sequence]) continue;
			auto& old = prior->value;
			if (old.sequence == v.sequence && old.address == v.address && old != v && v == previous_.records[i].value)
			{
				events.push_back({Event::Kind::revision, prior->ordinal, i});
				old = v;
				++counts_.revisions;
			}
		}
		previous_ = std::move(current);
		return events;
	}
} // namespace retinue::warframe::combat
