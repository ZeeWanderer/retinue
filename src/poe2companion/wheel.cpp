module;
#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <utility>

module retinue.poe2.companion.presentation;

namespace retinue::poe2::companion
{
	using namespace std::chrono_literals;
	namespace
	{
		constexpr double turn = 2 * std::numbers::pi;
	}

	double Wheel::angle(unsigned index) const
	{
		return turn * index / sectors() - turn / 4;
	}

	ui::Point Wheel::center(ui::Size canvas) const
	{
		return {std::clamp(origin.x * canvas.width, 112., canvas.width - 112.),
			std::clamp(origin.y * canvas.height, 112., canvas.height - 142.)};
	}

	bool Wheel::sample(ui::Point displacement, ui::Size canvas)
	{
		std::optional<unsigned> next;
		auto dial = center(canvas);
		auto x = origin.x * canvas.width + displacement.x - dial.x;
		auto y = origin.y * canvas.height + displacement.y - dial.y;
		// An edge-clamped dial can start far from the pointer. A tap must still cancel.
		if (std::hypot(displacement.x, displacement.y) >= 20 && std::hypot(x, y) >= 20)
		{
			auto count = sectors();
			auto sector = std::lround((std::atan2(y, x) / turn + .25) * count);
			auto index = unsigned((sector + count) % count);
			if (index < slots.size()) next = index;
		}
		return std::exchange(selected, next) != next;
	}

	bool Model::wheel_enabled(Shortcut key) const
	{
		switch (key)
		{
		case Shortcut::notes: return files.settings.wheel && files.issues[unsigned(Document::notes)].empty();
		case Shortcut::stash: return files.settings.stash_wheel;
		case Shortcut::commands: return files.settings.command_wheel;
		default: return false;
		}
	}

	void Model::begin_wheel(Shortcut key, ui::Point origin)
	{
		if (top() != Panel::hidden || wheel || saving || save || !wheel_enabled(key)) return;
		auto& dial = wheel.emplace();
		dial.shortcut = key;
		dial.origin = origin;
		auto& slots = dial.slots;
		using Slot = Wheel::Slot;
		if (key == Shortcut::notes)
		{
			for (auto& note : files.notes)
			{
				if (slots.size() == 10) break;
				auto index = unsigned(slots.size());
				auto mark =
					note.icon.find_first_not_of(' ') == std::string::npos ? std::to_string(index + 1) : note.icon;
				slots.emplace_back(note.title, std::move(mark), Slot::read, index);
			}
			if (files.notes.size() > 10) slots.emplace_back("All notes", "...", Slot::list);
			slots.emplace_back("Add note", "+", Slot::add);
		}
		else
		{
			bool stash = key == Shortcut::stash;
			for (unsigned i = 0; i < files.settings.presets.size(); ++i)
			{
				auto& entry = files.settings.presets[i];
				if (entry.stash == stash)
					slots.emplace_back(entry.name, std::to_string(slots.size() + 1), Slot::copy, i);
			}
			if (slots.size() < (stash ? 10 : 6)) slots.emplace_back("Add preset", "+", Slot::add);
			else slots.emplace_back(stash ? "Stash searches" : "Commands", "...", Slot::list);
		}
	}

	void Model::cancel_wheel()
	{
		wheel.reset();
	}

	bool Model::steer(ui::Point displacement, ui::Size canvas, bool down)
	{
		if (!wheel) return false;
		bool changed = wheel->sample(displacement, canvas);
		if (down) return changed;
		auto dial = std::move(*wheel);
		cancel_wheel();
		if (!dial.selected) return true;
		auto& slot = dial.slots[*dial.selected];
		if (slot.action == Wheel::Slot::copy) copy_preset(slot.index);
		else
		{
			shortcut(dial.shortcut);
			if (slot.action == Wheel::Slot::read) read_note(slot.index);
			if (slot.action == Wheel::Slot::add)
			{
				if (dial.shortcut == Shortcut::notes) edit_note(0);
				else edit_preset(files.settings.presets.size());
			}
		}
		return true;
	}
} // namespace retinue::poe2::companion
