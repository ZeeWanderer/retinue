module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>
#include <utf8_range.h>

module retinue.warframe.ui;

namespace retinue::warframe::ui
{
	using layout::Geometry;
	using layout::Offset;

	Status validate(Geometry const& g)
	{
		if (g.matrix < 24 || g.matrix > 0x1000 || g.matrix % 4 || g.control != g.matrix + 64 ||
			g.parent != g.matrix + 72 || g.name != g.matrix + 80 || g.alpha != g.matrix + 120 ||
			g.flags <= g.alpha + 8 || g.flags > 0x2000 || g.leaves.empty() || g.leaves.size() > 128 ||
			g.rectangles.empty() || g.rectangles.size() > 128)
			return fail(Errc::invalid, "invalid display transform bindings");
		auto table = [](Address key)
		{
			return key >= 0x1000 && key < 0xffffff00 && key % 8 == 0;
		};
		for (auto [key, field] : g.leaves)
			if (!table(key) || field <= g.flags || field > 0x1000 || field % 8)
				return fail(Errc::invalid, "invalid display leaf binding");
		for (auto [key, field] : g.rectangles)
			if (!table(key) || field < 16 || field > 0x1000 || field % 4)
				return fail(Errc::invalid, "invalid display bounds binding");
		return {};
	}

	Node const* Tree::find(Address address) const
	{
		auto p = std::ranges::lower_bound(nodes, address, {}, &Node::address);
		return p != nodes.end() && p->address == address ? &*p : nullptr;
	}

	namespace
	{
		constexpr unsigned max_nodes = 10000;
		constexpr unsigned max_depth = 32;

		template <typename T>
		bool finite(T const& values)
		{
			return std::ranges::all_of(values, [](float v) { return std::isfinite(v); });
		}

		std::optional<Offset> lookup(std::map<layout::Rva, Offset> const& table, Address base, Address target)
		{
			if (target < base || target - base > UINT32_MAX) return {};
			auto pos = table.find(target - base);
			if (pos == table.end()) return {};
			return pos->second;
		}

		Result<Bounds> local_bounds(Reader const& r, Geometry const& g, Address ref)
		{
			auto type = r.memory.field<Address>(ref);
			if (!type) return fail(Errc::decode, "missing display definition");
			auto field = lookup(g.rectangles, r.base, *type);
			if (!field || ref > UINT64_MAX - *field) return fail(Errc::decode, "unknown definition bounds method");
			auto rect = r.memory.field<Bounds>(ref + *field);
			if (!rect || !finite(*rect) || (*rect)[0] > (*rect)[1] || (*rect)[2] > (*rect)[3])
				return fail(Errc::decode, "invalid definition bounds");
			return rect;
		}

		Result<std::optional<std::string>> label(Observation& memory, Address at)
		{
			if (!at) return std::nullopt;
			std::string text(memory.available(at, 4096), '\0');
			if (text.empty() || !memory.read(at, text)) return fail(Errc::decode, "unreadable display text");
			auto end = text.find('\0');
			if (end == text.npos || !utf8_range_IsValid(text.data(), end))
				return fail(Errc::decode, "invalid display text");
			text.resize(end);
			return text;
		}

		Status children(Reader const& reader, std::span<char const> header, std::vector<Address>& out)
		{
			auto& memory = reader.memory;
			auto list = load<Vector>(header, reader.layout.children);
			out.clear();
			if (!list.used) return {};
			if (!valid(memory, list, max_nodes)) return fail(Errc::decode, "invalid display child vector");
			if (auto ok = pointers(memory, list, out); !ok) return ok;
			std::erase(out, Address{});
			return {};
		}

		using Matrix = std::array<float, 16>;
		struct Sample
		{
			Node node;
			std::vector<char> header;
			std::optional<Bounds> local;
			Matrix matrix;
			std::array<float, 2> opacity;
			bool parent_alive{}, shown{}, linked{};
			Address text{};
		};

		Result<bool> alive(Observation& m, Address parent, Address handle)
		{
			if (!parent) return true;
			if (!handle) return false;
			auto bytes = m.field<std::array<char, 9>>(handle);
			if (!bytes) return std::unexpected(bytes.error());
			return bytes->back() != 0;
		}

		Result<std::optional<Sample>> sample(Reader const& r, Geometry const& g, Address target)
		{
			auto& memory = r.memory;
			auto tables = memory.field<std::array<char, 24>>(target);
			if (!tables) return std::unexpected(tables.error());
			auto type = load(*tables, 0);
			bool container = matches(*tables, r.base, r.layout.container);
			bool text = matches(*tables, r.base, r.layout.text);
			if ((!container && type == r.base + r.layout.container.primary) ||
				(!text && type == r.base + r.layout.text.primary))
				return fail(Errc::decode, "display secondary type changed");
			auto field = lookup(g.leaves, r.base, type);
			if (!container && !field) return std::nullopt;
			Sample s;
			auto& n = s.node;
			n.address = target;
			n.kind = container ? "container" : text ? "text" : "leaf";
			s.header.resize(std::max<unsigned>(
				{g.flags + 1, container ? r.layout.children + 16 : *field + 8, text ? r.layout.text_size() : 0u}));
			if (auto ok = memory.read(target, s.header); !ok) return std::unexpected(ok.error());
			if (!std::ranges::equal(*tables, std::span(s.header).first(24)))
				return fail(Errc::decode, "display type changed during observation");
			auto instance = name(memory, s.header, g.name);
			if (!instance || !utf8_range_IsValid(instance->data(), instance->size()))
				return fail(Errc::decode, "invalid display instance name");
			n.name = std::move(*instance);
			n.parent = load(s.header, g.parent);
			auto active = alive(memory, n.parent, load(s.header, g.control));
			if (!active) return std::unexpected(active.error());
			s.parent_alive = *active;
			s.shown = (s.header[g.flags] & 1) != 0;
			s.matrix = load<Matrix>(s.header, g.matrix);
			s.opacity = load<std::array<float, 2>>(s.header, g.alpha);
			if (!finite(s.matrix) || !finite(s.opacity)) return fail(Errc::decode, "non-finite display geometry");
			if (container)
			{
				if (auto ok = children(r, s.header, n.children); !ok) return std::unexpected(ok.error());
			}
			else
			{
				auto rect = local_bounds(r, g, load(s.header, *field));
				if (rect) s.local = *rect;
				else n.unavailable = rect.error().operation;
			}
			if (text)
			{
				auto source = label_source(r.layout, s.header);
				if (!source) return std::unexpected(source.error());
				if (auto local = source->local)
				{
					if (!utf8_range_IsValid(local->data(), local->size()))
						return fail(Errc::decode, "invalid inline display text");
					n.text = *local;
				}
				else
				{
					s.text = source->external;
					auto value = label(memory, s.text);
					if (!value) return std::unexpected(value.error());
					n.text = std::move(*value);
				}
			}
			return s;
		}

		// Replay has immutable bytes. Live reads must still agree after the last
		// child is sampled, including strings and child arrays outside the header.
		Result<bool> consistent(Reader const& reader, Geometry const& g, std::map<Address, Sample> const& samples)
		{
			auto& memory = reader.memory;
			if (!memory.is_live()) return true;
			std::vector<char> buffer;
			std::vector<Address> items;
			for (auto& [address, s] : samples)
			{
				buffer.resize(s.header.size());
				if (auto ok = memory.read(address, buffer); !ok) return std::unexpected(ok.error());
				if (buffer != s.header) return false;
				auto active = alive(memory, s.node.parent, load(buffer, g.control));
				if (!active) return std::unexpected(active.error());
				if (*active != s.parent_alive) return false;
				if (s.node.kind == "container")
				{
					if (auto ok = children(reader, buffer, items); !ok) return std::unexpected(ok.error());
					if (items != s.node.children) return false;
				}
				if (s.text)
				{
					auto value = label(memory, s.text);
					if (!value) return std::unexpected(value.error());
					if (*value != s.node.text) return false;
				}
			}
			return true;
		}

		using Point = std::array<float, 4>;
		Point transform(Matrix const& matrix, Point const& point)
		{
			Point result{};
			for (unsigned col = 0; col < 4; ++col)
				for (unsigned row = 0; row < 4; ++row) result[row] += matrix[col * 4 + row] * point[col];
			return result;
		}

		Status project(Sample& s, Movie const& movie, std::map<Address, Sample> const& samples)
		{
			std::array<Point, 4> corners;
			if (s.local)
			{
				auto [x0, x1, y0, y1] = *s.local;
				corners = {{{x0, y0, 0, 1}, {x1, y0, 0, 1}, {x0, y1, 0, 1}, {x1, y1, 0, 1}}};
			}
			bool visible = true;
			float alpha = 1;
			auto current = &std::as_const(s);
			for (unsigned depth = 0;; ++depth)
			{
				if (depth == max_depth) return fail(Errc::decode, "display parent cycle/depth limit");
				if (!current->parent_alive) return fail(Errc::decode, "expired display parent");
				visible &= current->shown;
				alpha = alpha * current->opacity[0] + current->opacity[1];
				if (!std::isfinite(alpha)) return fail(Errc::decode, "non-finite display alpha");
				if (s.local)
					for (auto& p : corners) p = transform(current->matrix, p);
				if (!current->node.parent) break;
				auto parent = samples.find(current->node.parent);
				if (parent == samples.end()) return fail(Errc::decode, "unknown display ancestor");
				if (!current->linked) return fail(Errc::decode, "display parent/child links disagree");
				current = &parent->second;
			}
			if (s.local)
			{
				constexpr float max = std::numeric_limits<float>::max();
				Bounds b{max, max, -max, -max};
				for (auto& p : corners)
				{
					if (!finite(p) || std::abs(p[3]) < 1e-6f) return fail(Errc::decode, "invalid display projection");
					// Scaleform stores distances in twentieths of an unscaled pixel.
					float x = p[0] / p[3] / 20 / movie.scale_x, y = p[1] / p[3] / 20 / movie.scale_y;
					if (!std::isfinite(x) || !std::isfinite(y)) return fail(Errc::decode, "non-finite screen bounds");
					b = {std::min(b[0], x), std::min(b[1], y), std::max(b[2], x), std::max(b[3], y)};
				}
				s.node.bounds = b;
			}
			s.node.visible = visible && alpha > 0.01f;
			s.node.alpha = alpha;
			return {};
		}
	} // namespace

	Result<Tree> Reader::tree(
		Movie const& movie, Geometry const& geometry, unsigned limit, std::span<Address const> selected) const
	{
		auto start = Clock::now();
		if (!limit || limit > max_nodes || selected.size() > limit || movie.record < instance_offset ||
			!std::isfinite(movie.scale_x) || !std::isfinite(movie.scale_y) || movie.scale_x <= 0 || movie.scale_y <= 0)
			return fail(Errc::invalid, "invalid display tree request");
		if (auto ok = validate(geometry); !ok) return std::unexpected(ok.error());
		auto type = memory.field<Address>(movie.record - instance_offset);
		if (!type || *type != base + layout.vtable) return fail(Errc::decode, "Flash instance type changed");
		auto roots = registered(*this, movie);
		if (!roots) return std::unexpected(roots.error());
		std::ranges::sort(*roots);
		std::vector<Address> pending;
		if (selected.empty()) pending = *roots;
		else pending.assign(selected.begin(), selected.end());

		Tree result;
		std::unordered_set<Address> seen;
		std::map<Address, Sample> samples;
		unsigned edges{};
		while (!pending.empty())
		{
			auto address = pending.back();
			pending.pop_back();
			if (!address || !seen.insert(address).second) continue;
			if (seen.size() > limit) return fail(Errc::decode, "display tree node limit exceeded");
			auto value = sample(*this, geometry, address);
			if (!value) return std::unexpected(value.error());
			if (!*value)
			{
				++result.unknown;
				continue;
			}
			auto& node = (**value).node;
			edges += node.children.size();
			if (edges > 4 * max_nodes) return fail(Errc::decode, "display tree edge limit exceeded");
			if (selected.empty()) pending.insert(pending.end(), node.children.begin(), node.children.end());
			else if (node.parent) pending.push_back(node.parent);
			else if (!std::ranges::binary_search(*roots, address))
				return fail(Errc::decode, "selected display root is no longer registered");
			samples.emplace(address, std::move(**value));
		}
		auto stable = consistent(*this, geometry, samples);
		if (!stable) return std::unexpected(stable.error());
		result.consistent = *stable;
		for (auto& [parent, s] : samples)
		{
			for (auto child : s.node.children)
			{
				auto i = samples.find(child);
				if (i != samples.end() && i->second.node.parent == parent) i->second.linked = true;
			}
		}
		result.nodes.reserve(samples.size());
		for (auto& [_, s] : samples)
			if (auto ok = project(s, movie, samples); !ok) s.node.unavailable = ok.error().operation;
		for (auto& [_, s] : samples) result.nodes.push_back(std::move(s.node));
		result.ms = elapsed(start);
		return result;
	}
} // namespace retinue::warframe::ui
