module;

#include <Zydis/Zydis.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.poe2.layout;
import retinue.pattern;
import retinue.x64;

namespace retinue::poe2::detail
{
	namespace
	{
		using namespace image;
		struct Character
		{
			std::set<Offset> name, level, xp;
		};

		Character printer(Image const& image, Rva start, Bytes bytes)
		{
			Character fields;
			Register owner = none;
			bool prologue = true;
			enum class Label
			{
				name,
				level,
				xp,
				other
			} label{};
			unsigned remaining = 0;
			auto valid = decode(start, bytes,
				[&](Instruction const& i, std::size_t)
				{
					constexpr std::array saved{ZYDIS_REGISTER_RBX, ZYDIS_REGISTER_RSI, ZYDIS_REGISTER_RDI,
						ZYDIS_REGISTER_RBP, ZYDIS_REGISTER_R12, ZYDIS_REGISTER_R13, ZYDIS_REGISTER_R14,
						ZYDIS_REGISTER_R15};
					if (prologue && i.is(ZYDIS_MNEMONIC_MOV) && i.reg(1) == ZYDIS_REGISTER_RCX &&
						std::ranges::contains(saved, i.reg(0)))
						owner = i.reg(0);
					if (i.is(ZYDIS_MNEMONIC_CALL)) prologue = false;
					if (auto at = i.reference())
					{
						auto named = [&](Bytes name)
						{
							if (!image.wide_prefix(*at, name)) return false;
							auto data = image.tail(*at).substr(2 * name.size());
							while (data.size() >= 2 && (data[0] == ':' || data[0] == ' ') && !data[1])
								data.remove_prefix(2);
							return data.size() >= 2 && !data[0] && !data[1];
						};
						label = named("Character Name") ? Label::name :
						        named("Level")          ? Label::level :
						        named("Experience")     ? Label::xp :
						                                  Label::other;
						remaining = 10;
					}
					if (!remaining) return;
					--remaining;
					if (owner == none || i.base(1) != owner) return;
					auto displacement = i.args[1].mem.disp.value;
					if (displacement < 0 || displacement > UINT32_MAX) return;
					auto dest = i.args[0].size;
					auto source = i.args[1].size;
					if (label == Label::name && i.is(ZYDIS_MNEMONIC_LEA) && dest == 64)
						fields.name.insert(displacement);
					if (label == Label::level && dest == 32 && source == 8 &&
						(i.is(ZYDIS_MNEMONIC_MOVZX) || i.is(ZYDIS_MNEMONIC_MOVSX)))
						fields.level.insert(displacement);
					if (label == Label::xp && i.is(ZYDIS_MNEMONIC_MOV) && dest == 32 && source == 32)
						fields.xp.insert(displacement);
				});
			return valid ? fields : Character{};
		}

		using Witness = std::pair<Offset, Offset>;
		using Pairs = std::set<Witness>;
		using Store = std::pair<Offset, Rva>;
		using Type = std::pair<std::string_view, Rva>;
		using Slots = decltype(Panels::slots);

		Pairs visibility_pairs(Section const& code, Offset flags)
		{
			static constexpr Pattern test("48 85 c0 jz 8b 80 u4 c1 e8 0b a8 01 jz "
										  "48 8b 81 u4 48 85 c0 jz 8b 80 u4 c1 e8 0b a8 01");
			static constexpr Pattern load("48 8b 81 u4");
			Pairs pairs;
			test.each(code,
				[&](Site s)
				{
					if (s[0] != flags || s[2] != flags || !field(s[1], 8)) return true;
					for (unsigned gap = 0; gap <= 12 && s.start >= 7 + gap; ++gap)
					{
						auto first = load.at(code, s.start - 7 - gap);
						if (first && (*first)[0] != s[1] && field((*first)[0], 8)) pairs.emplace((*first)[0], s[1]);
					}
					return pairs.size() <= 64;
				});
			return pairs;
		}

		std::string_view panel_label(Image const& image, Rva rva)
		{
			constexpr std::array<Bytes, 5> labels{"Art/2DArt/UIImages/InGame/InventoryPanel/", "stash_control",
				"Art/2DArt/UIImages/Common/FourIconPassivePointRefundAll", "Art/2DArt/UIImages/InGame/CharacterPanel/",
				"EshopMainPage"};
			for (std::size_t i = 0; i < labels.size(); ++i)
				if (image.wide_prefix(rva, labels[i])) return panel_names[i];
			return {};
		}

		bool is_table(Image const& image, Rva rva)
		{
			if (rva % 8 || !image.data(rva, 8)) return false;
			auto pointer = image.value<std::uint64_t>(rva);
			auto method = pointer ? image.relative(*pointer) : std::nullopt;
			return method && image.text().contains(*method);
		}

		std::optional<Type> constructor(Image const& image, Rva start)
		{
			Bytes label;
			bool conflict = false;
			Register dest = none;
			std::optional<Rva> last, table, init;
			auto ok = decode(start, image.function(start, 32768),
				[&](Instruction const& i, std::size_t left)
				{
					if (!table && last && i.store(dest) && !i.args[0].mem.disp.value && is_table(image, *last))
						table = last;
					last = i.reference();
					dest = i.reg(0);
					if (last)
					{
						auto next = panel_label(image, *last);
						if (!next.empty())
						{
							if (!label.empty() && next != label) conflict = true;
							label = next;
						}
					}
					if (auto next = i.call(); next && left <= 128) init = next;
				});
			if (!ok || conflict || !table) return {};
			// Character panel artwork is loaded in the last initializer, not its constructor.
			if (label.empty() && init)
			{
				if (!decode(*init, image.function(*init, 32768),
						[&](Instruction const& i, std::size_t)
						{
							if (auto at = i.reference(); at && panel_label(image, *at) == "character_sheet")
								label = "character_sheet";
						}))
					return {};
			}
			if (label.empty()) return {};
			return Type{label, *table};
		}

		std::optional<Type> factory(Image const& image, Rva start)
		{
			std::optional<Type> type;
			bool ambiguous = false;
			auto ok = decode(start, image.function(start, 1024),
				[&](Instruction const& i, std::size_t)
				{
					if (auto target = i.call(); target && !ambiguous)
					{
						if (auto candidate = constructor(image, *target))
						{
							if (type) ambiguous = true;
							type = candidate;
						}
					}
				});
			if (!ok || ambiguous) return {};
			return type;
		}

		std::optional<Slots> resolve_owner(Image const& image, std::vector<Store> const& stores, Pairs const& pairs)
		{
			std::set<Offset> fields;
			for (auto [offset, _] : stores) fields.insert(offset);
			Pairs witnesses;
			for (auto pair : pairs)
				if (fields.contains(pair.first) && fields.contains(pair.second)) witnesses.insert(pair);
			if (witnesses.empty()) return {};
			std::map<Bytes, std::set<Store>> bindings;
			for (auto [offset, call] : stores)
				if (auto type = factory(image, call)) bindings[type->first].emplace(offset, type->second);
			if (bindings.size() < 2 || (!bindings.contains("inventory") && !bindings.contains("stash"))) return {};
			auto consistent = [&](Bytes name, Offset offset)
			{
				auto it = bindings.find(name);
				return it == bindings.end() || std::ranges::contains(it->second, offset, &Store::first);
			};
			// Two stash controls share a constructor; the primary one is tested
			// alongside inventory. Never infer a missing type just from slot order.
			std::erase_if(witnesses,
				[&](auto pair) { return !consistent("inventory", pair.first) || !consistent("stash", pair.second); });
			if (witnesses.empty()) return {};
			Slots result;
			for (auto& [name, candidates] : bindings)
			{
				if (name == "inventory" || name == "stash")
				{
					std::erase_if(candidates,
						[&](Store const& slot)
						{
							return !std::ranges::contains(
								witnesses, slot.first, name == "inventory" ? &Witness::first : &Witness::second);
						});
				}
				if (candidates.size() == 1)
				{
					auto [offset, type] = *candidates.begin();
					result.emplace(name, Panel{offset, type});
				}
			}
			return result;
		}
	} // namespace

	Result<Player> player(image::Image const& image, Getters const& getters)
	{
		if (!image.has_functions()) return fail(Errc::decode, "missing or invalid PoE2 method table");
		std::set<std::uint64_t> names;
		for (auto const& [at, name] : getters)
			if (name == "Player" && at <= UINT64_MAX - image.base) names.insert(image.base + at);
		if (names.empty()) return fail(Errc::decode, "Player component getter is unavailable");

		// A diagnostic printer and type getter are adjacent virtual methods.
		// Select a neighborhood, not a fixed vtable slot.
		std::set<Rva> methods;
		for (auto const& section : image.sections)
		{
			if (!section.readable() || section.code() || section.writable()) continue;
			auto b = section.bytes;
			for (std::size_t i = 0; i + 8 <= b.size(); i += 8)
			{
				if (!names.contains(*read<std::uint64_t>(b, i))) continue;
				for (auto j = i > 64 ? i - 64 : 0; j <= i + 64 && j + 8 <= b.size(); j += 8)
				{
					auto rva = image.relative(*read<std::uint64_t>(b, j));
					if (rva && image.text().contains(*rva)) methods.insert(*rva);
				}
				if (methods.size() > 512) return fail(Errc::decode, "too many Player method candidates");
			}
		}
		Character result;
		for (auto method : methods)
		{
			auto bytes = image.function(method, 8192);
			if (bytes.size() < 32) continue;
			auto found = printer(image, method, bytes);
			if (found.name.empty() || found.level.empty()) continue;
			result.name.merge(found.name);
			result.level.merge(found.level);
			result.xp.merge(found.xp);
		}
		if (result.name.size() != 1 || result.level.size() != 1)
			return fail(Errc::decode, "missing or ambiguous Player name and level");
		Result<Offset> xp = fail(Errc::decode, "missing or ambiguous Player experience");
		if (result.xp.size() == 1) xp = *result.xp.begin();
		return Player{*result.name.begin(), *result.level.begin(), xp};
	}

	Result<Panels> panels(image::Image const& image, Rva root, Offset flags)
	{
		auto pairs = visibility_pairs(image.text(), flags);
		if (pairs.empty() || pairs.size() > 64) return fail(Errc::decode, "missing or excessive PoE2 visibility pairs");
		if (!image.has_functions()) return fail(Errc::decode, "invalid panel method table");

		std::set<Rva> candidates;
		constexpr Pattern store("e8 ???? 48 89 u1 u4");
		constexpr Pattern wide("e8 ???? 49 89 u1 u4");
		for (auto* p : {&store, &wide})
		{
			p->each(image.text(),
				[&](Site s)
				{
					if ((s[0] & 0xf8) == 0x80 && (s[0] & 7) != 4 && std::ranges::contains(pairs, s[1], &Witness::first))
						if (auto f = image.containing(s.start)) candidates.insert(f->start);
					return candidates.size() <= 256;
				});
		}
		if (candidates.size() > 256) return fail(Errc::decode, "too many PoE2 panel initializers");
		std::optional<Slots> result;
		for (auto start : candidates)
		{
			// Re-decode the whole method: an apparent call inside an immediate
			// does not prove either the factory or the register owning a field.
			std::map<Register, std::vector<Store>> owners;
			std::optional<Rva> previous;
			if (!decode(start, image.function(start, 128 * 1024),
					[&](Instruction const& i, std::size_t)
					{
						if (previous && i.store(ZYDIS_REGISTER_RAX))
						{
							auto d = i.args[0].mem.disp.value;
							if (d > 0 && d < 0x10000 && field(d, 8)) owners[i.base(0)].emplace_back(d, *previous);
						}
						previous = i.call();
					}))
				continue;
			for (auto const& [_, stores] : owners)
			{
				auto slots = resolve_owner(image, stores, pairs);
				if (!slots) continue;
				if (result) return fail(Errc::decode, "ambiguous PoE2 UI initializer");
				result = std::move(slots);
			}
		}
		if (!result) return fail(Errc::decode, "PoE2 inventory panel initializer not found");
		return Panels{root, flags, std::move(*result)};
	}
} // namespace retinue::poe2::detail
