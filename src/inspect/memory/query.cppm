module;

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.memory.query;
export import retinue.inspect.memory.ranges;

namespace retinue::inspect::memory
{
	struct Coverage
	{
		std::uint64_t examined{}, unreadable{};
		bool depth{}, work{}, matches{};

		bool incomplete() const
		{
			return unreadable || depth || work || matches;
		}
		void describe(json::Document& out, yyjson_mut_val* parent) const
		{
			auto d = out.doc;
			yyjson_mut_obj_add_bool(d, parent, "truncated", incomplete());
			auto n = yyjson_mut_obj_add_obj(d, parent, "coverage");
			yyjson_mut_obj_add_uint(d, n, "examined_bytes", examined);
			yyjson_mut_obj_add_uint(d, n, "unreadable_blocks", unreadable);
			yyjson_mut_obj_add_bool(d, n, "depth_limited", depth);
			yyjson_mut_obj_add_bool(d, n, "work_limited", work);
			yyjson_mut_obj_add_bool(d, n, "match_limited", matches);
		}
	};

	Address word(char const* p)
	{
		Address n;
		std::memcpy(&n, p, sizeof n);
		return n;
	}

	export Status scan(Source& source, Selection const& selection, std::string_view pattern,
		std::optional<Range> target, unsigned limit, std::uint64_t budget, Fields result, auto match)
	{
		auto begin = Clock::now();
		auto slices = selection.select(source);
		unsigned hits = 0;
		auto width = target ? sizeof(Address) : pattern.size();
		if (!width || width > 4096 || !budget || !limit || limit > 1000000)
			return fail(Errc::invalid, "invalid memory search bounds");
		std::uint64_t candidates = 0;
		for (auto range : slices) candidates += range.size();
		Coverage coverage;
		constexpr std::size_t chunk = 4u << 20;
		std::vector<char> buffer(chunk + width - 1);
		for (auto slice : slices)
		{
			std::size_t tail = 0;
			auto next = slice.start;
			for (auto start = slice.start; start < slice.end;)
			{
				auto bytes = std::min({slice.end - start, chunk, budget - coverage.examined});
				if (!bytes)
				{
					coverage.work = true;
					break;
				}
				auto status = source.memory.read(start, std::span(buffer).subspan(tail, bytes));
				if (!status)
				{
					if (status.error().code == Errc::cancelled) coverage.work = true;
					++coverage.unreadable;
					break;
				}
				std::string_view data(buffer.data(), tail + bytes);
				auto base = start - tail;
				auto i = next - base;
				if (target) i += (8 - next % 8) % 8;
				while (i + width <= data.size())
				{
					Address value{};
					if (target)
					{
						value = word(data.data() + i);
						if (!target->contains(value))
						{
							i += 8;
							continue;
						}
					}
					else
					{
						i = data.find(pattern, i);
						if (i == data.npos) break;
					}
					match(base + i, value, *slice.region);
					i += width;
					next = base + i;
					if (++hits >= limit)
					{
						coverage.examined += next - start;
						coverage.matches = true;
						break;
					}
				}
				if (coverage.matches) break;
				coverage.examined += bytes;
				start += bytes;
				tail = std::min(data.size(), width - 1);
				next = std::max(next, start - tail);
				std::memmove(buffer.data(), data.data() + data.size() - tail, tail);
			}
			if (coverage.work || coverage.matches) break;
		}
		if (!source.memory.current()) return fail(Errc::invalid, "game exited during search");
		coverage.describe(result.out, result.node);
		result.number("candidate_bytes", candidates);
		result.number("searched_bytes", coverage.examined);
		result.number("total_ms", std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begin).count());
		return {};
	}

	export Status search(Source& source, Selection const& selection, std::string_view pattern,
		std::optional<Range> target, unsigned limit, std::uint64_t budget)
	{
		Record out;
		source.describe(out);
		selection.describe(out, out.root);
		Fields result{out, out.root};
		if (target)
		{
			char description[64];
			std::snprintf(description, sizeof description, "pointer:0x%llx..0x%llx", (unsigned long long)target->start,
				(unsigned long long)target->end);
			result.text("pattern", description);
		}
		else result.text("pattern", hex(pattern));
		auto matches = result.array("matches");
		auto found = [&](Address at, Address value, Mapping const& region)
		{
			auto hit = result.add(matches);
			hit.number("address", at);
			yyjson_mut_obj_add_str(out.doc, hit.node, "region", region.path.c_str());
			if (target) hit.number("pointer", value);
		};
		if (auto ok = scan(source, selection, pattern, target, limit, budget, result, found); !ok) return ok;
		return out.print();
	}

	export struct Walk
	{
		unsigned block_size = 512, depth = 16, blocks = 8192, stride = 8;
		bool valid() const
		{
			return block_size >= 8 && block_size <= 65536 && depth <= 64 && blocks && blocks <= 65536 &&
			       (stride == 1 || stride == 2 || stride == 4 || stride == 8) && block_size <= (32u << 20) / blocks;
		}
	};

	namespace
	{
		Slice const* find(std::span<Slice const> slices, Address at)
		{
			auto pos = std::ranges::upper_bound(slices, at, {}, &Range::start);
			if (pos == slices.begin() || !(pos - 1)->contains(at)) return nullptr;
			return &*(pos - 1);
		}

		struct Visit
		{
			Address at, field;
			unsigned parent, depth;
		};

		Result<bool> traverse(Source& source, std::span<Slice const> slices, Address root, Walk options,
			std::optional<Range> target, Record& out, yyjson_mut_val* node)
		{
			if (!find(slices, root)) return fail(Errc::invalid, "root outside selected recording or mappings");
			auto doc = out.doc;
			yyjson_mut_obj_add_uint(doc, node, "root", root);
			if (target)
			{
				auto range = yyjson_mut_obj_add_obj(doc, node, "target");
				yyjson_mut_obj_add_uint(doc, range, "start", target->start);
				yyjson_mut_obj_add_uint(doc, range, "end", target->end);
			}
			else yyjson_mut_obj_add_null(doc, node, "target");
			auto hops = yyjson_mut_obj_add_arr(doc, node, "hops");
			std::vector<Visit> queue{{root, 0, 0, 0}};
			std::unordered_set<Address> seen{root};
			std::vector<char> bytes(options.block_size);
			unsigned count = 0;
			Coverage coverage;
			for (unsigned index = 0; index < queue.size() && !yyjson_mut_arr_size(hops); ++index)
			{
				auto [at, field, parent, depth] = queue[index];
				auto n = std::min<Address>(find(slices, at)->end - at, options.block_size);
				auto status = source.memory.read(at, std::span(bytes).first(n));
				if (!status)
				{
					if (status.error().code == Errc::cancelled)
					{
						coverage.work = true;
						break;
					}
					++coverage.unreadable;
					continue;
				}
				coverage.examined += n;
				++count;
				for (unsigned i = 0; i + 8 <= n; i += options.stride)
				{
					auto value = word(bytes.data() + i);
					Visit next{value, at + i, index, depth + 1};
					if (target && target->contains(value))
					{
						for (auto v = next; v.depth; v = queue[v.parent])
						{
							auto item = yyjson_mut_obj(doc);
							yyjson_mut_obj_add_uint(doc, item, "block_address", queue[v.parent].at);
							yyjson_mut_obj_add_uint(doc, item, "pointer_address", v.field);
							yyjson_mut_obj_add_uint(doc, item, "target_address", v.at);
							yyjson_mut_arr_prepend(hops, item);
						}
						break;
					}
					if (!value || seen.contains(value)) continue;
					if (!find(slices, value))
					{
						if (!source.memory.is_live() && source.memory.readable(value, 1) &&
							!source.memory.available(value, 1))
							++coverage.unreadable;
					}
					else if (depth == options.depth) coverage.depth = true;
					else if (queue.size() >= options.blocks) coverage.work = true;
					else
					{
						seen.insert(value);
						queue.push_back(next);
					}
				}
			}
			yyjson_mut_obj_add_uint(doc, node, "blocks", count);
			coverage.describe(out, node);
			return coverage.incomplete();
		}
	} // namespace

	export Status path(Source& source, Selection const& selection, Walk options, Address root, Range target)
	{
		Record out;
		source.describe(out);
		auto settings = yyjson_mut_obj_add_obj(out.doc, out.root, "options");
		selection.describe(out, settings);
		yyjson_mut_obj_add_uint(out.doc, settings, "block_size", options.block_size);
		yyjson_mut_obj_add_uint(out.doc, settings, "max_depth", options.depth);
		yyjson_mut_obj_add_uint(out.doc, settings, "max_blocks", options.blocks);
		yyjson_mut_obj_add_uint(out.doc, settings, "stride", options.stride);
		auto status = traverse(source, selection.select(source), root, options, target, out,
			yyjson_mut_obj_add_obj(out.doc, out.root, "path"));
		if (!status) return std::unexpected(status.error());
		if (!source.memory.current()) return fail(Errc::invalid, "game exited during traversal");
		return out.print();
	}

	export Status retain(Source& source, Selection const& selection, Walk options, std::span<Address const> roots,
		std::string const& output)
	{
		using namespace std::chrono;
		auto timestamp = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
		auto slices = selection.select(source);
		Record out;
		source.describe(out);
		auto addresses = yyjson_mut_obj_add_arr(out.doc, out.root, "roots");
		auto walks = yyjson_mut_obj_add_arr(out.doc, out.root, "walks");
		auto& memory = source.memory;
		bool incomplete = memory.capture().truncated;
		for (auto root : roots)
		{
			yyjson_mut_arr_add_uint(out.doc, addresses, root);
			auto walk = traverse(source, slices, root, options, {}, out, yyjson_mut_arr_add_obj(out.doc, walks));
			if (!walk) return std::unexpected(walk.error());
			incomplete |= *walk;
		}
		if (!selection.ranges.empty())
		{
			for (auto wanted : selection.ranges)
			{
				auto slice = find(slices, wanted.start);
				if (!slice || slice->end < wanted.end) incomplete = true;
			}
			std::vector<char> bytes;
			for (auto slice : slices)
			{
				auto n = std::min(slice.size(), memory.limits().bytes - memory.used());
				if (!n)
				{
					incomplete = true;
					break;
				}
				bytes.resize(n);
				if (!memory.read(slice.start, bytes) || n != slice.size()) incomplete = true;
			}
		}
		if (memory.recorded().data.empty()) return fail(Errc::invalid, "no selected memory available");
		if (!memory.current()) return fail(Errc::invalid, "game exited during capture");
		auto ok = capture::publish(output, memory, out, timestamp, incomplete);
		if (!ok) return ok;
		return out.print();
	}
} // namespace retinue::inspect::memory
