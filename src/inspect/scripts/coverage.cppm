module;

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <yyjson.h>

export module retinue.inspect.scripts.coverage;
import retinue.inspect.scripts.json;
import retinue.inspect.output;
import retinue.inspect.scripts.snapshots;
import retinue.warframe.scripts;

namespace retinue::inspect::script
{
	using namespace warframe::scripts;

	namespace
	{
		struct Locations
		{
			std::uint64_t count{};
			std::vector<std::string> examples;
			std::string_view name;

			void add(std::string_view path, unsigned n)
			{
				count += n;
				if (examples.size() < 8) examples.emplace_back(path);
			}

			void append(yyjson_mut_doc* doc, yyjson_mut_val* table, std::string key) const
			{
				auto* entry = yyjson_mut_obj(doc);
				yyjson_mut_obj_add(table, yyjson_mut_strcpy(doc, key.c_str()), entry);
				yyjson_mut_obj_add_uint(doc, entry, "count", count);
				if (name.empty()) yyjson_mut_obj_add_null(doc, entry, "name");
				else yyjson_mut_obj_add_strn(doc, entry, "name", name.data(), name.size());
				auto* paths = yyjson_mut_obj_add_arr(doc, entry, "examples");
				for (auto& p : examples) yyjson_mut_arr_add_str(doc, paths, p.c_str());
			}
		};
	} // namespace

	export Status coverage(Snapshot const& snapshot)
	{
		Record out;
		auto* root = snapshot.manifest();
		auto& dialect = snapshot.dialect;
		auto digest = fingerprint(profile_data(out.doc, dialect));
		if (!digest) return std::unexpected(digest.error());
		out.number("schema", 1);
		out.field("snapshot", yyjson_get_str(yyjson_obj_get(root, "name")));
		out.field("executable_sha256", dialect.executable.c_str());
		out.field("profile_sha256", digest->c_str());
		out.field("counting",
			"Known instruction boundaries only; stops at the first unknown opcode in each prototype. Atoms count constant-table entries.");
		out.put("capture_errors", yyjson_val_mut_copy(out.doc, yyjson_obj_get(root, "errors")));
		auto* incomplete = yyjson_mut_obj_add_obj(out.doc, out.root, "incomplete");
		auto& paths = snapshot.entries;
		std::map<unsigned, Locations> operations, atoms;
		for (auto& [path, record] : paths)
		{
			auto chunk = snapshot.decode(path);
			if (!chunk)
			{
				auto* errors = yyjson_mut_obj_add_arr(out.doc, incomplete, path.data());
				yyjson_mut_arr_add_str(out.doc, errors, chunk.error().operation.data());
				continue;
			}
			for (unsigned i = 0; i < chunk->counts.size(); ++i)
			{
				if (!chunk->counts[i]) continue;
				operations[i].name = dialect.instructions[i]->name;
				operations[i].add(path, chunk->counts[i]);
			}
			for (auto [id, n] : chunk->atoms)
			{
				if (auto it = dialect.symbols.find(id); it != dialect.symbols.end()) atoms[id].name = it->second;
				atoms[id].add(path, n);
			}
			if (chunk->complete()) continue;
			auto* errors = yyjson_mut_obj_add_arr(out.doc, incomplete, path.data());
			for (std::size_t i = 0; i < chunk->functions.size(); ++i)
			{
				auto& fn = chunk->functions[i];
				if (!fn.uncertain) continue;
				auto pc = *fn.uncertain;
				auto op = std::uint8_t(fn.word(pc));
				auto reason = dialect.instructions[op] ?
				                  std::format("truncated AUX, prototype {}, PC {}", i, pc) :
				                  std::format("unmapped opcode 0x{:02x}, prototype {}, PC {}", op, i, pc);
				yyjson_mut_arr_add_strcpy(out.doc, errors, reason.c_str());
			}
		}
		out.number("scripts", paths.size());
		out.number("fully_decoded", paths.size() - yyjson_mut_obj_size(incomplete));
		auto* ops = yyjson_mut_obj_add_obj(out.doc, out.root, "opcodes");
		for (auto& [id, entry] : operations) entry.append(out.doc, ops, std::format("0x{:02x}", id));
		auto* ids = yyjson_mut_obj_add_obj(out.doc, out.root, "atoms");
		for (auto& [id, entry] : atoms) entry.append(out.doc, ids, std::format("0x{:08x}", id));
		return out.print();
	}
} // namespace retinue::inspect::script
