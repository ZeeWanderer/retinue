module;

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.scripts.changes;
import retinue.inspect.files;
import retinue.inspect.scripts.snapshots;
import retinue.warframe.scripts;

namespace retinue::inspect::script
{
	using namespace warframe::scripts;
	namespace
	{
		// Compare typed bodies directly, with literal strings dereferenced. The
		// structural key omits atom IDs; the exact key includes them in occurrence order.
		struct Body
		{
			std::array<unsigned, 5> header;
			std::string_view types;
			std::vector<std::uint32_t> words;
			std::vector<std::pair<unsigned, std::string_view>> constants;
			std::vector<std::uint64_t> children;
			auto operator<=>(Body const&) const = default;
		};

		struct Projection
		{
			std::vector<unsigned> structure, exact;
			std::string encoding;
		};

		struct Index
		{
			std::map<Body, unsigned> bodies;
			std::map<std::pair<unsigned, std::vector<std::uint32_t>>, unsigned> bindings;

			Result<Projection> index(Chunk const& chunk, Profile const& profile)
			{
				Projection out;
				out.encoding = *chunk.bytes;
				for (auto& fn : chunk.functions)
				{
					Body body{
						{fn.stack, fn.parameters, fn.upvalues, fn.vararg, fn.flags}, fn.types, {}, {}, fn.children};
					body.words.reserve(fn.size());
					for (std::size_t pc = 0; pc < fn.size();)
					{
						auto word = fn.word(pc);
						auto& op = *profile.instructions[std::uint8_t(word)];
						word = (word & op.operand_mask()) | op.canonical;
						body.words.push_back(word);
						auto at = fn.code_offset + pc * 4;
						out.encoding[at] = char(op.canonical);
						out.encoding[at + 3] = char(word >> 24);
						if (op.aux) body.words.push_back(fn.word(pc + 1));
						pc += op.aux ? 2 : 1;
					}
					std::vector<std::uint32_t> atoms;
					for (auto& constant : fn.constants)
					{
						if (constant.atom)
						{
							body.constants.emplace_back(1, std::string_view{});
							atoms.push_back(*constant.atom);
						}
						else if (constant.string_id)
						{
							auto id = *constant.string_id;
							if (!id || id > chunk.strings.size()) return fail(Errc::decode, "invalid string constant");
							body.constants.emplace_back(3, chunk.strings[id - 1]);
						}
						else body.constants.emplace_back(0, constant.bytes);
					}
					auto key = bodies.try_emplace(std::move(body), bodies.size()).first->second;
					out.structure.push_back(key);
					out.exact.push_back(
						bindings.try_emplace(std::pair{key, std::move(atoms)}, bindings.size()).first->second);
				}
				return out;
			}
		};

		void dependencies(Chunk const& chunk, std::set<std::string>& paths)
		{
			for (auto value : chunk.strings)
			{
				if (value.starts_with('/') && value.ends_with(".lua") && !value.contains('\0')) paths.emplace(value);
				else if ((value.starts_with("Lotus.") || value.starts_with("EE.")) &&
						 value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.") ==
							 value.npos)
				{
					std::string path(value);
					std::ranges::replace(path, '.', '/');
					paths.emplace("/" + path + ".lua");
				}
			}
		}

		struct Match
		{
			std::size_t before, after;
			bool changed;
		};
	} // namespace

	export struct Change
	{
		char const* status = "unsupported_or_corrupt";
		std::string error;
		bool raw_changed{};
		std::optional<std::size_t> old_size, new_size;
		unsigned matched{}, except_atoms{};
		std::vector<Match> matches;
		std::set<std::string> paths;

		bool review() const
		{
			return std::string_view(status) != "unchanged" && std::string_view(status) != "opcode_encoding_only";
		}

		yyjson_mut_val* json(yyjson_mut_doc* doc) const
		{
			auto* result = yyjson_mut_obj(doc);
			yyjson_mut_obj_add_str(doc, result, "status", status);
			if (error.empty()) yyjson_mut_obj_add_null(doc, result, "error");
			else yyjson_mut_obj_add_strcpy(doc, result, "error", error.c_str());
			if (old_size) yyjson_mut_obj_add_uint(doc, result, "old_prototypes", *old_size);
			else yyjson_mut_obj_add_null(doc, result, "old_prototypes");
			if (new_size) yyjson_mut_obj_add_uint(doc, result, "new_prototypes", *new_size);
			else yyjson_mut_obj_add_null(doc, result, "new_prototypes");
			yyjson_mut_obj_add_uint(doc, result, "matched_prototypes", matched);
			yyjson_mut_obj_add_uint(doc, result, "bodies_matching_except_atoms", except_atoms);
			auto* common = yyjson_mut_obj_add_arr(doc, result, "prototype_matches");
			for (auto& m : matches)
			{
				auto* item = yyjson_mut_arr_add_obj(doc, common);
				yyjson_mut_obj_add_uint(doc, item, "before", m.before);
				yyjson_mut_obj_add_uint(doc, item, "after", m.after);
				yyjson_mut_obj_add_bool(doc, item, "atoms_changed", m.changed);
			}
			auto* deps = yyjson_mut_obj_add_arr(doc, result, "possible_dependencies");
			for (auto& path : paths) yyjson_mut_arr_add_strcpy(doc, deps, path.c_str());
			return result;
		}
	};

	namespace
	{
		void compare_bodies(
			Change& change, Snapshot const& before, Chunk const& a, Snapshot const& after, Chunk const& b)
		{
			Index index;
			auto old = index.index(a, before.dialect);
			auto next = index.index(b, after.dialect);
			if (!old || !next)
			{
				change.error = (!old ? old.error() : next.error()).operation;
				return;
			}
			change.old_size = a.functions.size();
			change.new_size = b.functions.size();
			if (a.main == b.main && old->exact == next->exact)
			{
				if (old->encoding != next->encoding) change.status = "metadata_or_layout_changed_review";
				else change.status = change.raw_changed ? "opcode_encoding_only" : "unchanged";
			}
			else if (a.main == b.main && old->structure == next->structure) change.status = "atom_rebinding_review";
			else change.status = "code_or_constants_changed_review";

			std::vector<unsigned> exact(index.bindings.size());
			for (auto id : old->exact) ++exact[id];
			for (auto id : next->exact)
				if (exact[id])
				{
					++change.matched;
					--exact[id];
				}
			struct Locations
			{
				unsigned old_count{}, new_count{};
				std::size_t target{};
			};
			std::vector<Locations> sites(index.bodies.size());
			for (auto id : old->structure) ++sites[id].old_count;
			for (std::size_t i = 0; i < next->structure.size(); ++i)
			{
				auto& entry = sites[next->structure[i]];
				++entry.new_count;
				entry.target = i;
			}
			for (auto& s : sites) change.except_atoms += std::min(s.old_count, s.new_count);
			for (std::size_t i = 0; i < old->structure.size(); ++i)
			{
				auto& s = sites[old->structure[i]];
				if (s.old_count == 1 && s.new_count == 1)
					change.matches.push_back({i, s.target, old->exact[i] != next->exact[s.target]});
			}
		}
	} // namespace

	export Change changes(Snapshot const& before, Snapshot const& after, std::string_view path)
	{
		Change result;
		auto digest = [&](Snapshot const& s)
		{
			auto it = s.entries.find(path);
			return it == s.entries.end() ? std::string_view{} : files::string(yyjson_obj_get(it->second, "sha256"));
		};
		result.raw_changed = digest(before) != digest(after);
		auto read = [&](Snapshot const& s) -> std::optional<Chunk>
		{
			if (!s.entries.contains(path)) return {};
			auto data = s.decode(path);
			if (!data)
			{
				result.error = data.error().operation;
				return {};
			}
			dependencies(*data, result.paths);
			for (std::size_t i = 0; i < data->functions.size(); ++i)
			{
				auto& fn = data->functions[i];
				if (!fn.uncertain) continue;
				auto pc = *fn.uncertain;
				auto op = std::uint8_t(fn.word(pc));
				result.error = s.dialect.instructions[op] ?
				                   std::format("truncated AUX, prototype {}, PC {}", i, pc) :
				                   std::format("unmapped opcode 0x{:02x}, prototype {}, PC {}", op, i, pc);
				break;
			}
			return std::move(*data);
		};
		auto a = read(before);
		auto b = read(after);
		if (result.error.empty())
		{
			if (!a) result.status = "not_in_baseline_snapshot";
			else if (!b) result.status = "not_in_target_snapshot";
			else compare_bodies(result, before, *a, after, *b);
		}
		return result;
	}
} // namespace retinue::inspect::script
