module;

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

module retinue.warframe.ui;
import retinue.warframe.controls_p;

namespace retinue::warframe::ui
{
	namespace
	{
		using namespace std::string_view_literals;
		constexpr auto inventory = "/Lotus/Interface/InventoryTest.swf"sv;
		constexpr auto squad = "/Lotus/Interface/ThemedSquadOverlay.swf"sv;
		constexpr auto popup = "/Lotus/Interface/ItemInfoPopup.swf"sv;

		Result<Movie const*> unique(Registry const& registry, std::string_view path)
		{
			Movie const* found{};
			for (auto& m : registry.movies)
			{
				if (m.path != path) continue;
				if (found) return fail(Errc::decode, "ambiguous kiosk movie");
				found = &m;
			}
			return found;
		}

		// Unnamed wrappers and additional containers can appear between named roles.
		bool path(Tree const& tree, Node const& n, controls::Path roles)
		{
			auto need = roles.end();
			auto current = &n;
			for (unsigned i = 0; current && i < 32; ++i)
			{
				if (current->name == need[-1] && --need == roles.begin()) return true;
				if (!current->parent) break;
				current = tree.find(current->parent);
			}
			return false;
		}

		bool gate_label(Tree const& tree, Node const& n)
		{
			return n.name == controls::kiosk.back() && path(tree, n, controls::kiosk);
		}

		bool item_title(Tree const& tree, Node const& n)
		{
			return n.name == controls::item.back() && path(tree, n, controls::item);
		}

		using controls::plain;

		std::optional<unsigned> price(std::string_view label)
		{
			// U+E000..U+F8FF: icon numbering is not stable across game updates.
			if (label.size() < 5 || label[3] != ' ') return {};
			auto icon = reinterpret_cast<unsigned char const*>(label.data());
			if (icon[0] < 0xee || icon[0] > 0xef || (icon[0] == 0xef && icon[1] > 0xa3)) return {};
			label.remove_prefix(4);
			unsigned amount{};
			auto [end, error] = std::from_chars(label.data(), label.data() + label.size(), amount);
			if (error != std::errc{} || end != label.data() + label.size()) return {};
			return amount;
		}

		bool contains(Bounds outer, Bounds inner)
		{
			return inner[0] < inner[2] && inner[1] < inner[3] && inner[0] >= outer[0] && inner[1] >= outer[1] &&
			       inner[2] <= outer[2] && inner[3] <= outer[3];
		}

		Result<bool> open(Tree const& tree)
		{
			Node const* title{};
			for (auto& n : tree.nodes)
			{
				if (!gate_label(tree, n)) continue;
				if (title) return fail(Errc::decode, "ambiguous kiosk title");
				title = &n;
			}
			if (!title || !title->unavailable.empty()) return fail(Errc::decode, "kiosk title unavailable");
			return title->visible && plain(title->text) == "INVENTORY/DUCAT KIOSK";
		}

		Result<std::optional<Hover>> hovered(Movie const& movie, Tree const& tree)
		{
			Node const* title{};
			bool known = false;
			for (auto& n : tree.nodes)
			{
				if (!item_title(tree, n)) continue;
				known = true;
				if (!n.unavailable.empty()) return fail(Errc::decode, "tooltip title geometry unavailable");
				if (!n.visible) continue;
				if (title) return fail(Errc::decode, "ambiguous tooltip title");
				title = &n;
			}
			if (!known) return fail(Errc::decode, "tooltip title missing");
			if (!title) return std::nullopt;
			auto item = plain(title->text);
			if (item.empty() || item.size() > 256) return fail(Errc::decode, "tooltip item name unavailable");
			std::optional<Bounds> panel, label;
			unsigned amount{};
			for (auto& n : tree.nodes)
			{
				if (!n.visible) continue;
				// TitleBg can name the rectangle itself or a container whose
				// unnamed child supplies the projected bounds.
				if (n.bounds && path(tree, n, controls::panel))
				{
					if (panel || !n.unavailable.empty()) return fail(Errc::decode, "ambiguous tooltip panel");
					panel = n.bounds;
				}
				if (n.name != controls::live_price.back() || !path(tree, n, controls::live_price)) continue;
				auto value = price(plain(n.text));
				if (!value) continue;
				if (label || !n.bounds || !n.unavailable.empty() || !*value || *value > 1000)
					return fail(Errc::decode, "invalid or ambiguous ducat price");
				label = n.bounds;
				amount = *value;
			}
			if (!panel || !label || !contains(*panel, *label) ||
				!contains({0, 0, float(movie.width), float(movie.height)}, *panel))
				return fail(Errc::decode, "missing or invalid tooltip bounds");
			return Hover{std::move(item), amount, movie.width, movie.height, *panel, *label, 1 / movie.scale_y};
		}
	} // namespace

	Result<Tree> Kiosk::Path::read(Reader const& r, layout::Geometry const& g, Movie const& m, bool tooltip)
	{
		if (movie == m.record && !targets.empty())
		{
			auto partial = r.tree(m, g, 256, targets);
			if (partial && partial->consistent &&
				std::ranges::all_of(dependencies,
					[&](Binding const& b)
					{
						auto n = partial->find(b.address);
						return n && n->parent == b.parent && n->children == b.children && n->name == b.name;
					}))
				return partial;
		}

		*this = {};
		auto tree = r.tree(m, g, 2048);
		if (!tree) return std::unexpected(tree.error());
		if (!tree->consistent) return fail(Errc::decode, "display changed during discovery");
		std::unordered_set<Address> seen;
		for (auto& n : tree->nodes)
		{
			if (tooltip ? !(item_title(*tree, n) || path(*tree, n, controls::panel) || path(*tree, n, controls::tags)) :
						  !gate_label(*tree, n))
				continue;
			targets.push_back(n.address);
			auto p = &std::as_const(n);
			while (p && seen.insert(p->address).second)
			{
				dependencies.push_back({p->address, p->parent, p->name, p->children});
				p = p->parent ? tree->find(p->parent) : nullptr;
			}
		}
		if (dependencies.size() <= 256) movie = m.record;
		else *this = {};
		return tree;
	}

	Result<KioskState> Kiosk::observe(Reader const& r, layout::Geometry const& g, Registry const& movies)
	{
		passed_gate_ = false;
		auto present = unique(movies, inventory);
		if (!present) return std::unexpected(present.error());
		if (!*present)
		{
			*this = {};
			return KioskState{};
		}
		auto bar = unique(movies, squad);
		if (!bar) return std::unexpected(bar.error());
		if (!*bar)
		{
			*this = {};
			return KioskState{};
		}
		auto title = gate_.read(r, g, **bar, false);
		if (!title) return std::unexpected(title.error());
		auto active = open(*title);
		if (!active) return std::unexpected(active.error());
		if (!*active)
		{
			popup_ = {};
			return KioskState{};
		}
		passed_gate_ = true;
		auto info = unique(movies, popup);
		if (!info) return std::unexpected(info.error());
		if (!*info)
		{
			popup_ = {};
			return KioskState{true, {}};
		}
		auto data = popup_.read(r, g, **info, true);
		if (!data) return std::unexpected(data.error());
		auto item = hovered(**info, *data);
		if (!item) return std::unexpected(item.error());
		return KioskState{true, std::move(*item)};
	}
} // namespace retinue::warframe::ui
