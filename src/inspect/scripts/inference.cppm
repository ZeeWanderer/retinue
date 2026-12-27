module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.scripts.inference;
import retinue.inspect.files;
import retinue.inspect.output;
import retinue.inspect.scripts.json;
import retinue.inspect.scripts.snapshots;
import retinue.warframe.scripts;

namespace retinue::inspect::script
{
	using namespace warframe::scripts;
	namespace
	{
		struct Site
		{
			std::string resource;
			std::size_t before, after, index;
			bool prologue = false;
		};

		struct Evidence
		{
			std::size_t observations{};
			std::set<unsigned> candidates;
			std::vector<Site> anchors;

			void add(unsigned id, std::size_t limit, std::string const& path, std::size_t before, std::size_t after,
				std::size_t index, bool prologue = false)
			{
				candidates.insert(id);
				++observations;
				if (anchors.size() < limit) anchors.emplace_back(path, before, after, index, prologue);
			}
		};

		bool constants_match(Prototype const& a, Chunk const& left, Prototype const& b, Chunk const& right)
		{
			if (a.constants.size() != b.constants.size()) return false;
			for (std::size_t i = 0; i < a.constants.size(); ++i)
			{
				auto& x = a.constants[i];
				auto& y = b.constants[i];
				if (x.atom && y.atom) continue;
				if (x.string_id && y.string_id)
				{
					auto l = *x.string_id, r = *y.string_id;
					if (!l || l > left.strings.size() || !r || r > right.strings.size() ||
						left.strings[l - 1] != right.strings[r - 1])
						return false;
				}
				else if (x.bytes != y.bytes) return false;
			}
			return true;
		}

		// Use only verified baseline instruction boundaries. Both raw opcodes and
		// predicted lookup slots can change, but the auxiliary operands must agree.
		bool operands_match(Prototype const& a, Prototype const& b, Profile const& baseline)
		{
			for (std::size_t pc = 0; pc < a.size();)
			{
				auto& op = *baseline.instructions[std::uint8_t(a.word(pc))];
				if ((a.word(pc) ^ b.word(pc)) & op.operand_mask()) return false;
				if (op.aux && a.word(pc + 1) != b.word(pc + 1)) return false;
				pc += op.aux ? 2 : 1;
			}
			return true;
		}

		auto signature(Prototype const& fn)
		{
			return std::tuple{
				fn.size(), fn.stack, fn.parameters, fn.upvalues, fn.vararg, fn.flags, fn.types, fn.constants.size()};
		}

		struct Inference
		{
			Profile const& baseline;
			std::map<unsigned, Evidence> opcodes, atoms;
			unsigned matched{}, ambiguous{};

			void observe(std::string const& path, Chunk const& left, Chunk const& right)
			{
				auto& old = left.functions;
				auto& next = right.functions;
				using Key = decltype(signature(old.front()));
				std::map<Key, std::vector<std::size_t>> groups;
				for (std::size_t j = 0; j < next.size(); ++j)
					if (next[j].size() >= 8 && next[j].children.empty()) groups[signature(next[j])].push_back(j);
				std::vector<unsigned> uses(next.size());
				std::map<std::size_t, std::size_t> pairs;
				bool prologue_seen = false;
				for (std::size_t i = 0; i < old.size(); ++i)
				{
					auto& a = old[i];
					if (!prologue_seen && a.vararg && a.size() && (a.word(0) >> 8) == a.parameters)
					{
						auto& op = baseline.instructions[std::uint8_t(a.word(0))];
						if (op && op->canonical == 65)
						{
							prologue_seen = true;
							for (std::size_t j = 0; j < next.size(); ++j)
							{
								auto& b = next[j];
								if (b.vararg && b.size() && (b.word(0) >> 8) == b.parameters)
									opcodes[std::uint8_t(b.word(0))].add(65, 8, path, i, j, 0, true);
							}
						}
					}
					if (a.uncertain || a.size() < 8 || !a.children.empty()) continue;
					auto group = groups.find(signature(a));
					if (group == groups.end()) continue;
					std::optional<std::size_t> hit;
					for (auto j : group->second)
					{
						auto& b = next[j];
						if (!operands_match(a, b, baseline) || !constants_match(a, left, b, right)) continue;
						if (hit)
						{
							++ambiguous;
							hit.reset();
							break;
						}
						hit = j;
					}
					if (hit)
					{
						pairs.emplace(i, *hit);
						++uses[*hit];
					}
				}
				for (auto [i, j] : pairs)
				{
					if (uses[j] != 1)
					{
						++ambiguous;
						continue;
					}
					++matched;
					auto& a = old[i];
					auto& b = next[j];
					for (std::size_t pc = 0; pc < a.size();)
					{
						auto& op = *baseline.instructions[std::uint8_t(a.word(pc))];
						opcodes[std::uint8_t(b.word(pc))].add(op.canonical, 8, path, i, j, pc);
						pc += op.aux ? 2 : 1;
					}
					for (std::size_t k = 0; k < a.constants.size(); ++k)
						if (a.constants[k].atom && b.constants[k].atom)
							atoms[*b.constants[k].atom].add(*a.constants[k].atom, 4, path, i, j, k);
				}
			}
		};

		yyjson_mut_val* entry(Record& out, yyjson_mut_val* table, unsigned id, Evidence const& ev, bool atom)
		{
			auto* doc = out.doc;
			auto* result = yyjson_mut_obj(doc);
			yyjson_mut_obj_add(table, yyjson_mut_strcpy(doc, std::to_string(id).c_str()), result);
			yyjson_mut_obj_add_uint(doc, result, "observations", ev.observations);
			auto* anchors = yyjson_mut_obj_add_arr(doc, result, "anchors");
			for (auto& site : ev.anchors)
			{
				auto* item = yyjson_mut_arr_add_obj(doc, anchors);
				if (!atom)
					yyjson_mut_obj_add_str(doc, item, "method", site.prologue ? "vararg_prologue" : "matching_body");
				yyjson_mut_obj_add_str(doc, item, "resource", site.resource.c_str());
				yyjson_mut_obj_add_uint(doc, item, "old_prototype", site.before);
				yyjson_mut_obj_add_uint(doc, item, "new_prototype", site.after);
				yyjson_mut_obj_add_uint(doc, item, atom ? "constant_index" : "pc", site.index);
			}
			auto* candidates = yyjson_mut_obj_add_arr(doc, result, atom ? "previous_ids" : "canonical_candidates");
			for (auto value : ev.candidates) yyjson_mut_arr_add_uint(doc, candidates, value);
			return result;
		}

		std::map<unsigned, unsigned> uses(std::map<unsigned, Evidence> const& table)
		{
			std::map<unsigned, unsigned> counts;
			for (auto& [id, evidence] : table)
				for (auto n : evidence.candidates) ++counts[n];
			return counts;
		}
	} // namespace

	export Status infer(Snapshot const& before, Snapshot const& after, std::string const& filename)
	{
		Record out;
		out.number("schema", 1);
		out.field("baseline", yyjson_get_str(yyjson_obj_get(before.manifest(), "name")));
		out.field("target", yyjson_get_str(yyjson_obj_get(after.manifest(), "name")));
		Inference result{before.dialect, {}, {}};
		auto* errors = yyjson_mut_obj_add_obj(out.doc, out.root, "errors");
		for (auto& [path, record] : before.entries)
		{
			if (!after.entries.contains(path)) continue;
			auto a = before.decode(path);
			auto b = after.decode(path);
			if (a && b) result.observe(std::string(path), *a, *b);
			else
				yyjson_mut_obj_add(errors, yyjson_mut_strcpy(out.doc, path.data()),
					yyjson_mut_str(out.doc, (!a ? a.error() : b.error()).operation.data()));
		}
		out.number("matched_bodies", result.matched);
		out.number("ambiguous_bodies", result.ambiguous);
		Profile candidate;
		candidate.id = after.dialect.executable.substr(0, 12);
		candidate.executable = after.dialect.executable;
		candidate.status = "candidate";
		auto* conflicts = yyjson_mut_obj_add_arr(out.doc, out.root, "conflicts");
		auto* evidence = yyjson_mut_obj_add_obj(out.doc, out.root, "evidence");
		auto reverse = uses(result.opcodes);
		for (auto& [raw, ev] : result.opcodes)
		{
			entry(out, evidence, raw, ev, false);
			auto canonical = *ev.candidates.begin();
			std::string reason;
			if (ev.candidates.size() != 1) reason = std::format("raw 0x{:02x} has multiple canonical candidates", raw);
			else if (reverse[canonical] != 1)
				reason = std::format("canonical {} has multiple raw candidates", canonical);
			else if (std::ranges::any_of(after.dialect.mapping_order, [&](auto index)
						 { return (raw == index) != (after.dialect.instructions[index]->canonical == canonical); }))
				reason = std::format("raw 0x{:02x} conflicts with target profile", raw);
			if (!reason.empty())
			{
				yyjson_mut_arr_add_strcpy(out.doc, conflicts, reason.c_str());
				continue;
			}
			for (auto& op : before.dialect.instructions)
			{
				if (!op || op->canonical != canonical) continue;
				candidate.instructions[raw] = op;
				candidate.mapping_order.push_back(raw);
				break;
			}
		}
		auto* atoms = yyjson_mut_obj_add_obj(out.doc, out.root, "atom_candidates");
		auto atom_uses = uses(result.atoms);
		for (auto& [id, ev] : result.atoms)
		{
			auto* item = entry(out, atoms, id, ev, true);
			auto previous = *ev.candidates.begin();
			bool ambiguous = ev.candidates.size() != 1 || atom_uses[previous] > 1;
			yyjson_mut_obj_add_bool(out.doc, item, "ambiguous", ambiguous);
			auto symbol = before.dialect.symbols.find(previous);
			if (!ambiguous && symbol != before.dialect.symbols.end())
				yyjson_mut_obj_add_str(out.doc, item, "suggested_name", symbol->second.c_str());
			else yyjson_mut_obj_add_null(out.doc, item, "suggested_name");
		}
		auto* data = profile_data(out.doc, candidate);
		out.put("profile", data);
		if (auto status = out.print(); !status) return status;
		if (yyjson_mut_arr_size(conflicts) || yyjson_mut_obj_size(errors))
			return fail(Errc::invalid, "inference conflicts or errors; no profile written");
		if (candidate.mapping_order.empty()) return fail(Errc::invalid, "no unambiguous opcode anchors found");
		if (filename.empty()) return {};
		files::JsonText json(yyjson_mut_val_write(data, YYJSON_WRITE_PRETTY, nullptr), std::free);
		if (!json) return fail(Errc::decode, "serialize profile");
		return publish(filename, json.get());
	}
} // namespace retinue::inspect::script
