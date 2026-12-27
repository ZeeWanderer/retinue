module;

#include <algorithm>
#include <array>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <expected>
#include <iconv.h>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module retinue.inspect.ui.text;
export import retinue.inspect.ui.output;

namespace retinue::inspect::screens
{
	using session::Address;

	namespace
	{
		struct Match
		{
			Address address;
			bool wide;
			std::string label, context;
			std::vector<Address> references;
			bool truncated{};
		};
		struct Term
		{
			std::string_view value;
			std::string wide;
			std::vector<Match> matches;
			bool truncated{};
		};

		Result<std::string> encode(std::string_view term)
		{
			if (term.empty() || term.size() > 512) return fail(Errc::invalid, "expected 1..512 bytes per term");
			auto converter = ::iconv_open("UTF-16LE", "UTF-8");
			if (converter == (iconv_t)-1) return fail(Errc::decode, "UTF-16 conversion unavailable");
			std::string input(term), output(512, '\0');
			auto from = input.data(), to = output.data();
			auto in = input.size(), left = output.size();
			auto status = ::iconv(converter, &from, &in, &to, &left);
			::iconv_close(converter);
			if (status == std::size_t(-1) || in) return fail(Errc::invalid, "invalid or oversized UTF-16 term");
			output.resize(output.size() - left);
			return output;
		}

		std::string context(std::string_view data, std::size_t pos, std::size_t width)
		{
			auto start = pos > 48 ? pos - 48 : 0;
			std::string value(data.substr(start, pos + width + 80 - start));
			for (char& c : value)
			{
				if (c == '\n' || c == '\r' || c == '\t') c = ' ';
				else if (c < 32 || c > 126) c = '.';
			}
			return value;
		}
	} // namespace

	export Result<std::vector<Address>> search_text(
		memory::Source& source, std::span<std::string const> requested, Output out)
	{
		using namespace std::chrono;
		auto started = steady_clock::now();
		std::set<std::string_view> unique;
		std::vector<Term> terms;
		unsigned overlap = 0;
		for (auto& term : requested)
		{
			if (!unique.insert(term).second) continue;
			if (unique.size() > 16) return fail(Errc::invalid, "expected at most 16 distinct terms");
			auto wide = encode(term);
			if (!wide) return std::unexpected(wide.error());
			overlap = std::max<unsigned>(overlap, std::max(term.size(), wide->size()) - 1);
			terms.push_back({term, std::move(*wide), {}});
		}
		if (terms.empty()) return fail(Errc::invalid, "expected at least one search term");
		auto ranges = memory::Selection{}.select(source);
		Chunks chunks{source.memory, ranges};
		auto found = chunks.pass(overlap,
			[&](Address base, std::string_view data, session::Mapping const& region) -> Status
			{
				for (auto& term : terms)
				{
					if (term.truncated) continue;
					for (bool wide : {false, true})
					{
						std::string_view pattern = wide ? std::string_view(term.wide) : term.value;
						for (auto at = data.find(pattern); at != data.npos;
							at = data.find(pattern, at + pattern.size()))
						{
							auto address = base + at;
							if (at < overlap &&
								std::ranges::any_of(
									term.matches, [&](auto& m) { return m.address == address && m.wide == wide; }))
								continue;
							if (term.matches.size() == 128)
							{
								term.truncated = true;
								break;
							}
							auto label = region.permissions + " " + (region.path.empty() ? "anonymous" : region.path);
							term.matches.push_back(
								{address, wide, std::move(label), context(data, at, pattern.size()), {}});
						}
					}
				}
				return {};
			});
		if (!found) return std::unexpected(found.error());
		auto mid = steady_clock::now();
		std::bitset<65536> suffix;
		std::map<Address, std::vector<Match*>> targets;
		for (auto& term : terms)
			for (auto& m : term.matches)
			{
				suffix.set(m.address & 65535);
				targets[m.address].push_back(&m);
			}
		if (!targets.empty())
		{
			auto refs = chunks.pass(7,
				[&](Address base, std::string_view data, session::Mapping const&) -> Status
				{
					for (std::size_t at = (8 - base % 8) % 8; at + 8 <= data.size(); at += 8)
					{
						Address address;
						std::memcpy(&address, data.data() + at, 8);
						if (!suffix[address & 65535]) continue;
						auto it = targets.find(address);
						if (it == targets.end()) continue;
						for (auto match : it->second)
						{
							if (match->references.size() >= 128) match->truncated = true;
							else match->references.push_back(base + at);
						}
					}
					return {};
				});
			if (!refs) return std::unexpected(refs.error());
		}
		auto end = steady_clock::now();
		std::vector<Address> roots;
		out.number("pid", source.pid);
		auto list = out.array("terms");
		for (auto& term : terms)
		{
			auto t = out.add(list);
			t.text("term", term.value);
			t.flag("truncated", term.truncated);
			auto matches = t.array("matches");
			for (auto& m : term.matches)
			{
				auto n = t.add(matches);
				n.number("address", m.address);
				roots.push_back(m.address);
				n.text("encoding", m.wide ? "utf16le" : "utf8");
				n.text("region", m.label);
				n.text("context", m.context);
				n.flag("references_truncated", m.truncated);
				auto references = n.array("references");
				for (Address addr : m.references)
				{
					auto ref = n.add(references);
					ref.number("pointer_address", addr);
					auto r = addr < 0xb0 ? nullptr : source.memory.mapping(addr - 0xb0, 1);
					if (r && r->heap())
					{
						ref.number("display_object_candidate", addr - 0xb0);
						roots.push_back(addr - 0xb0);
					}
				}
			}
		}
		auto stats = out.object("metrics");
		std::size_t bytes = 0;
		for (auto& range : ranges) bytes += range.size();
		stats.number("regions", ranges.size());
		stats.number("mapped_bytes_per_pass", bytes);
		stats.number("text_scan_ms", duration_cast<milliseconds>(mid - started).count());
		stats.number("reference_scan_ms", duration_cast<milliseconds>(end - mid).count());
		stats.number("total_ms", duration_cast<milliseconds>(end - started).count());
		return roots;
	}

	export Status find(memory::Source& source, std::span<std::string const> terms)
	{
		Record out;
		source.describe(out);
		auto result = search_text(source, terms, Output{out, out.root}.object("text"));
		if (!result) return std::unexpected(result.error());
		if (!source.memory.current()) return fail(Errc::invalid, "game exited during UI search");
		return out.print();
	}
} // namespace retinue::inspect::screens
