module;

#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utf8_range.h>
#include <yyjson.h>

export module retinue.inspect.scripts.output;
import retinue.inspect.output;
import retinue.inspect.files;
import retinue.warframe.scripts;

namespace retinue::inspect::script
{
	using namespace warframe::scripts;
	namespace
	{
		yyjson_mut_val* bytes(yyjson_mut_doc* doc, std::string_view data)
		{
			auto* array = yyjson_mut_arr(doc);
			for (unsigned char b : data) yyjson_mut_arr_add_uint(doc, array, b);
			return array;
		}

		yyjson_mut_val* string(yyjson_mut_doc* doc, std::string_view data)
		{
			if (!utf8_range_IsValid(data.data(), data.size())) return yyjson_mut_null(doc);
			return yyjson_mut_strn(doc, data.data(), data.size());
		}

		yyjson_mut_val* prototype(yyjson_mut_doc* doc, std::size_t index, Prototype const& fn)
		{
			auto* out = yyjson_mut_obj(doc);
			yyjson_mut_obj_add_uint(doc, out, "index", index);
			yyjson_mut_obj_add_uint(doc, out, "code_offset", fn.code_offset);
			yyjson_mut_obj_add_uint(doc, out, "max_stack_size", fn.stack);
			yyjson_mut_obj_add_uint(doc, out, "parameters", fn.parameters);
			yyjson_mut_obj_add_uint(doc, out, "upvalues", fn.upvalues);
			yyjson_mut_obj_add_bool(doc, out, "vararg", fn.vararg);
			yyjson_mut_obj_add_uint(doc, out, "flags", fn.flags);
			yyjson_mut_obj_add_val(doc, out, "type_info", bytes(doc, fn.types));
			auto* words = yyjson_mut_obj_add_arr(doc, out, "words");
			for (std::size_t pc = 0; pc < fn.size(); ++pc) yyjson_mut_arr_add_uint(doc, words, fn.word(pc));
			if (fn.uncertain) yyjson_mut_obj_add_uint(doc, out, "uncertain_from_pc", *fn.uncertain);
			else yyjson_mut_obj_add_null(doc, out, "uncertain_from_pc");
			auto* constants = yyjson_mut_obj_add_arr(doc, out, "constants");
			for (auto& item : fn.constants) yyjson_mut_arr_append(constants, bytes(doc, item.bytes));
			auto* children = yyjson_mut_obj_add_arr(doc, out, "children");
			for (auto child : fn.children) yyjson_mut_arr_add_uint(doc, children, child);
			yyjson_mut_obj_add_uint(doc, out, "line_defined", fn.line);
			yyjson_mut_obj_add_uint(doc, out, "debug_name", fn.debug_name);
			return out;
		}

		Result<std::string> format_constant(Constant const& item, Chunk const& chunk)
		{
			Record out;
			if (item.atom) out.number("atom", *item.atom);
			else if (item.string_id)
			{
				auto id = *item.string_id;
				if (!id || id > chunk.strings.size()) return fail(Errc::decode, "invalid string constant index");
				auto value = chunk.strings[id - 1];
				auto* node = string(out.doc, value);
				if (yyjson_mut_is_null(node))
				{
					node = yyjson_mut_obj(out.doc);
					yyjson_mut_obj_add_val(out.doc, node, "bytes", bytes(out.doc, value));
				}
				out.put("string", node);
			}
			else out.put("raw", bytes(out.doc, item.bytes));
			std::unique_ptr<char, decltype(&std::free)> json(yyjson_mut_val_write(out.root, 0, nullptr), std::free);
			if (!json) return fail(Errc::allocation, "format constant");
			return std::string(json.get());
		}
	} // namespace

	export Status info(Record& out, Profile const& profile, Chunk const& chunk)
	{
		auto* doc = out.doc;
		auto* s = yyjson_mut_obj_add_obj(doc, out.root, "script");
		yyjson_mut_obj_add_str(doc, s, "adapter", profile.id.c_str());
		yyjson_mut_obj_add_str(doc, s, "executable_sha256", profile.executable.c_str());
		yyjson_mut_obj_add_uint(doc, s, "bytecode_version", 9);
		yyjson_mut_obj_add_uint(doc, s, "type_version", 3);
		yyjson_mut_obj_add_uint(doc, s, "byte_count", chunk.bytes->size());
		yyjson_mut_obj_add_uint(doc, s, "main_prototype", chunk.main);
		auto* ops = yyjson_mut_obj_add_arr(doc, s, "opcode_coverage");
		for (unsigned raw = 0; raw < chunk.counts.size(); ++raw)
		{
			if (!chunk.counts[raw]) continue;
			auto& op = *profile.instructions[raw];
			auto* entry = yyjson_mut_arr_add_obj(doc, ops);
			yyjson_mut_obj_add_uint(doc, entry, "raw", raw);
			yyjson_mut_obj_add_uint(doc, entry, "canonical", op.canonical);
			yyjson_mut_obj_add_strn(doc, entry, "name", op.name.data(), op.name.size());
			yyjson_mut_obj_add_uint(doc, entry, "instructions", chunk.counts[raw]);
		}
		auto* atoms = yyjson_mut_obj_add_arr(doc, s, "atom_constants");
		for (auto& [value, count] : chunk.atoms)
		{
			auto* atom = yyjson_mut_arr_add_obj(doc, atoms);
			yyjson_mut_obj_add_uint(doc, atom, "value", value);
			yyjson_mut_obj_add_strcpy(doc, atom, "hex", std::format("0x{:08x}", value).c_str());
			yyjson_mut_obj_add_uint(doc, atom, "occurrences", count);
		}
		auto* strings = yyjson_mut_obj_add_arr(doc, s, "strings");
		for (std::size_t i = 0; i < chunk.strings.size(); ++i)
		{
			auto* value = yyjson_mut_arr_add_obj(doc, strings);
			yyjson_mut_obj_add_uint(doc, value, "index", i + 1);
			yyjson_mut_obj_add_val(doc, value, "text", string(doc, chunk.strings[i]));
			yyjson_mut_obj_add_val(doc, value, "bytes", bytes(doc, chunk.strings[i]));
		}
		auto* functions = yyjson_mut_obj_add_arr(doc, s, "prototypes");
		for (std::size_t i = 0; i < chunk.functions.size(); ++i)
			yyjson_mut_arr_append(functions, prototype(doc, i, chunk.functions[i]));
		return out.print();
	}

	export Status disassemble(Profile const& profile, Chunk const& chunk)
	{
		auto text = std::format(
			"; Warframe Luau v9 profile {} ({})\n; Instruction fields: A B C, signed D; AUX retained separately\n",
			profile.id, profile.status);
		auto out = std::back_inserter(text);
		for (std::size_t i = 0; i < chunk.functions.size(); ++i)
		{
			auto& fn = chunk.functions[i];
			std::format_to(out, "\nprototype {}: params={} upvalues={} stack={} children=[", i, fn.parameters,
				fn.upvalues, fn.stack);
			for (std::size_t j = 0; j < fn.children.size(); ++j)
				std::format_to(out, "{}{}", j ? ", " : "", fn.children[j]);
			text += "]\n";
			for (std::size_t j = 0; j < fn.constants.size(); ++j)
			{
				auto& item = fn.constants[j];
				auto value = format_constant(item, chunk);
				if (!value) return std::unexpected(value.error());
				std::format_to(out, "  K{}: {}", j, *value);
				if (item.atom)
				{
					std::format_to(out, " ; __wf_atom_{:08x}", *item.atom);
					if (auto it = profile.symbols.find(*item.atom); it != profile.symbols.end())
						std::format_to(out, " = {}", it->second);
				}
				text += '\n';
			}
			for (std::size_t pc = 0; pc < fn.size();)
			{
				auto word = fn.word(pc);
				auto& op = *profile.instructions[std::uint8_t(word)];
				std::format_to(out, "  {:04} {:16} A={} B={} C={} D={} ; raw=0x{:08x}", pc, op.name,
					std::uint8_t(word >> 8), std::uint8_t(word >> 16), std::uint8_t(word >> 24),
					std::int16_t(word >> 16), word);
				if (op.aux) std::format_to(out, " AUX=0x{:08x}", fn.word(pc + 1));
				text += '\n';
				pc += op.aux ? 2 : 1;
			}
		}
		return files::output(text);
	}
} // namespace retinue::inspect::script
