module;
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cctype>
#include <expected>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yaml.h>

module retinue.cli.forma;
import retinue.files;
import retinue.operations;

namespace retinue::cli::forma
{
	namespace
	{
		// The schema walk has fixed depth and bounded lists. Never expand a YAML
		// graph into a recursive tree, including for an untrusted saved plan.
		struct Reader
		{
			yaml_document_t doc{};
			std::string error;
			std::size_t remaining = 4 * 1024 * 1024;
			~Reader()
			{
				yaml_document_delete(&doc);
			}
		};

		struct Node
		{
			Reader& reader;
			yaml_node_t* value;
			void reject(std::string reason) const
			{
				if (!reader.error.empty()) return;
				if (value) reason = "line " + std::to_string(value->start_mark.line + 1) + ": " + reason;
				reader.error = std::move(reason);
			}
			Node at(int index) const
			{
				return {reader, yaml_document_get_node(&reader.doc, index)};
			}
			std::string_view scalar() const
			{
				if (!value) return {};
				if (value->type != YAML_SCALAR_NODE)
				{
					reject("expected a scalar");
					return {};
				}
				auto& s = value->data.scalar;
				return {reinterpret_cast<char const*>(s.value), s.length};
			}
			bool absent() const
			{
				if (!value) return true;
				if (value->type != YAML_SCALAR_NODE || value->data.scalar.style != YAML_PLAIN_SCALAR_STYLE)
					return false;
				auto v = scalar();
				return v.empty() || v == "~" || v == "null" || v == "Null" || v == "NULL";
			}
			Node operator[](std::string_view key) const
			{
				if (!value) return {reader, nullptr};
				if (value->type != YAML_MAPPING_NODE) reject("expected a mapping");
				else
				{
					auto& pairs = value->data.mapping.pairs;
					for (auto* p = pairs.start; p != pairs.top; ++p)
						if (at(p->key).scalar() == key) return at(p->value);
				}
				return {reader, nullptr};
			}
			std::vector<Node> list(unsigned max, bool required = false) const
			{
				std::vector<Node> out;
				if (!required && absent()) return out;
				if (!value || value->type != YAML_SEQUENCE_NODE) reject("expected a list");
				else
				{
					auto& items = value->data.sequence.items;
					if (items.top - items.start > max) reject("too many entries");
					else
						for (auto* p = items.start; p != items.top; ++p) out.push_back(at(*p));
				}
				if (required && out.empty()) reject("expected a nonempty list");
				return out;
			}
			std::string text(std::size_t limit = 1024) const
			{
				if (absent()) return {};
				auto result = scalar();
				if (result.size() > limit || result.size() > reader.remaining || result.contains('\0'))
				{
					reject("invalid or oversized text");
					return {};
				}
				reader.remaining -= result.size();
				return std::string(result);
			}
			std::string require(char const* field, std::size_t limit = 1024) const
			{
				auto s = (*this)[field].text(limit);
				if (s.empty()) reject(std::string("missing ") + field);
				return s;
			}
			std::optional<unsigned> number(unsigned limit = 65535) const
			{
				if (absent()) return {};
				auto s = scalar();
				unsigned v{};
				auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
				if (ec != std::errc{} || end != s.data() + s.size() || v > limit)
				{
					reject("expected a nonnegative integer within range");
					return {};
				}
				return v;
			}
			bool flag(bool fallback = false) const
			{
				if (absent()) return fallback;
				auto v = text(8);
				for (auto& c : v) c = char(std::tolower(static_cast<unsigned char>(c)));
				if (v != "true" && v != "false") reject("expected true or false");
				return v == "true";
			}
			std::string polarity() const
			{
				return absent() ? "none" : text(32);
			}
		};

		void labels(Node row, auto& build)
		{
			for (auto a : row["arcanes"].list(16))
			{
				if (a.value->type == YAML_SCALAR_NODE)
				{
					auto name = a.text();
					if (name.empty()) a.reject("empty arcane");
					build.arcanes.emplace_back(name, std::nullopt);
				}
				else build.arcanes.emplace_back(a.require("name"), a["rank"].number(128));
			}
			for (auto name : row["ability_override"].list(16)) build.ability_override.push_back(name.text());
		}

		std::string slot_id(Node slot)
		{
			auto s = slot.text(128);
			return s == "stance" ? "aura" : s;
		}

		FormaLoadout loadout(Node root)
		{
			FormaLoadout dst;
			auto item = root["item"], opts = root["constraints"];
			dst.item = item["name"].text();
			auto type = item.require("type", 32);
			for (auto& c : type) c = char(std::tolower(static_cast<unsigned char>(c)));
			if (type != "warframe" && type != "melee" && type != "weapon" && type != "companion" && type != "necramech")
				item.reject("unsupported item type");
			dst.capacity = item["capacity"].number(512).value_or(0) * (item["reactor"].flag() ? 2u : 1u);
			if (!dst.capacity || dst.capacity > 512) item.reject("invalid equipment capacity");
			dst.needs_unlock = !item["swap_unlocked"].flag(true);
			dst.allow_omni = opts["allow_omni"].flag();
			dst.allow_umbral = opts["allow_umbral_forma"].flag();
			dst.prefer_omni = opts["prefer_omni"].flag();
			dst.max_cost = opts["max_forma"].number();
			for (auto slot : item["slots"].list(12, true))
				dst.slots.emplace_back(std::to_string(dst.slots.size() + 1), "mod", slot.polarity());
			if (item["aura_slot"].value || type == "warframe" || type == "melee")
				dst.slots.emplace_back("aura", type == "melee" ? "stance" : "aura", item["aura_slot"].polarity());
			if (item["exilus_slot"].value || type == "warframe" || type == "weapon" || type == "melee")
				dst.slots.emplace_back("exilus", "exilus", item["exilus_slot"].polarity());
			if (dst.slots.size() > 12) item.reject("too many equipment slots");
			auto find = [&](auto const& id)
			{
				return std::ranges::find(dst.slots, id, &FormaLoadout::Slot::id);
			};
			for (auto lock : item["swap_locked_slots"].list(12))
			{
				auto it = find(slot_id(lock));
				if (it == dst.slots.end()) lock.reject("unknown swap lock");
				else it->swap_locked = true;
			}
			std::set<std::string> names;
			for (auto row : root["builds"].list(32, true))
			{
				auto& build = dst.members.emplace_back();
				build.id = row.require("name", 512);
				if (!names.insert(build.id).second) row.reject("duplicate build name");
				labels(row, build);
				for (auto e : row["elemental_order"].list(4)) build.elemental_order.push_back(e.text(16));
				std::set<std::string> occupied;
				for (auto m : row["mods"].list(12))
				{
					auto& mod = build.mods.emplace_back();
					mod.name = m.require("name");
					mod.slot = slot_id(m["slot"]);
					mod.fixed = !mod.slot.empty();
					if (mod.fixed && (find(mod.slot) == dst.slots.end() || !occupied.insert(mod.slot).second))
						m.reject("unknown or duplicate mod slot");
					mod.polarity = m["polarity"].text(32);
					mod.drain = m["cost"].number(512);
					mod.rank = m["rank"].number(128);
					for (auto e : m["elements"].list(4)) mod.elements.push_back(e.text(16));
				}
			}
			return dst;
		}

		void source(Sheet& sheet, FormaLoadout const& input)
		{
			sheet.source = true;
			auto& data = sheet.data;
			data.item = input.item;
			for (auto& s : input.slots) data.slots.emplace_back(s.id, s.polarity, s.polarity);
			for (auto& m : input.members)
			{
				auto& build = data.builds.emplace_back();
				build.member = m.id;
				build.arcanes = m.arcanes;
				build.ability_override = m.ability_override;
				for (auto& mod : m.mods)
					build.assignments.emplace_back(
						mod.slot, mod.slot, mod.polarity, mod.drain.value_or(0), mod.name, mod.rank);
			}
		}

		// Pre-C++ plans only recorded the destination board and names by slot.
		// Never follow their config path or imply that an unknown slot was neutral.
		void legacy(Sheet& sheet, Node root)
		{
			auto& plan = sheet.data;
			auto fit = [&](Node row) -> FormaPlan::Fit&
			{
				auto name = row.require("build", 512);
				auto match = std::ranges::find(plan.builds, name, &FormaPlan::Fit::member);
				if (match != plan.builds.end()) return *match;
				if (plan.builds.size() >= 32)
				{
					row.reject("too many builds");
					return plan.builds.back();
				}
				auto& entry = plan.builds.emplace_back();
				entry.member = name;
				return entry;
			};
			auto cost = root["forma_cost"].number();
			if (!cost) root.reject("missing Forma cost");
			plan.cost = cost.value_or(0);
			for (auto s : root["plan"].list(12, true))
			{
				if (!s["polarity"].value) s.reject("missing slot polarity");
				plan.slots.emplace_back(s.require("slot", 128), "", s["polarity"].polarity());
			}
			for (auto row : root["slot_mods"].list(12))
				for (auto item : row["mods"].list(32))
					fit(item).assignments.emplace_back(
						"", row.require("slot", 128), "", 0, item.require("mod"), std::nullopt);
			for (auto row : root["build_arcanes"].list(32)) labels(row, fit(row));
		}

		void report(Sheet& sheet, Node root)
		{
			auto& plan = sheet.data;
			if (auto path = root["config"].text(4096); !path.empty()) sheet.origin = path;
			if (root["plan"].value) legacy(sheet, root);
			else
			{
				plan.item = root["item"].text();
				if (auto saved = root["saved"]; saved.value)
				{
					auto revision = saved.require("revision", 20);
					std::uint64_t number{};
					auto [end, ec] = std::from_chars(revision.data(), revision.data() + revision.size(), number);
					if (ec != std::errc{} || end != revision.data() + revision.size() || !number)
						saved.reject("invalid group revision");
					plan.saved.emplace(saved.require("id", 256), number);
				}
				auto cost = root["cost"].number();
				if (!cost) root.reject("missing Forma cost");
				plan.cost = cost.value_or(0);
				auto status = root.require("status");
				if (status == "feasible") plan.status = FormaPlan::Status::feasible;
				else if (status == "optimal") plan.status = FormaPlan::Status::optimal;
				else root.reject("expected a solved plan");
				for (auto s : root["slots"].list(12, true))
					plan.slots.emplace_back(s.require("id", 128), s.require("before", 32), s.require("after", 32));
				for (auto row : root["builds"].list(32, true))
				{
					auto& fit = plan.builds.emplace_back();
					fit.member = row.require("member", 512);
					fit.title = row["title"].text();
					labels(row, fit);
					fit.capacity = row["capacity"].number().value_or(0);
					auto used = row["used"].number();
					if (!fit.capacity || !used || *used > fit.capacity) row.reject("invalid capacity");
					fit.used = used.value_or(0);
					for (auto m : row["assignments"].list(12))
						fit.assignments.emplace_back(m["source"].text(128), m.require("slot", 128),
							m.require("polarity", 32), m["drain"].number().value_or(0), m["name"].text(),
							m["rank"].number(128));
				}
				for (auto op : root["operations"].list(24))
					plan.operations.emplace_back(
						op.require("slot", 128), op["swap_with"].text(128), op.require("polarity", 32));
				for (auto w : root["warnings"].list(768)) plan.warnings.push_back(w.text(4096));
			}
			std::set<std::string> slots, members;
			for (auto& s : plan.slots)
				if (!slots.insert(s.id).second) root.reject("duplicate plan slot");
			for (auto& fit : plan.builds)
			{
				if (!members.insert(fit.member).second) root.reject("duplicate build");
				std::set<std::string> assigned;
				for (auto& mod : fit.assignments)
					if (!slots.contains(mod.slot) || !assigned.insert(mod.slot).second)
						root.reject("unknown or duplicate plan slot");
			}
		}

		Parsed<unsigned> read(std::string const& path, auto accept)
		{
			auto bytes = files::read(path, 4 * 1024 * 1024);
			if (!bytes) return std::unexpected(std::string(bytes.error().operation));
			yaml_parser_t parser{};
			if (!yaml_parser_initialize(&parser)) return std::unexpected("cannot initialize YAML reader");
			struct Cleanup
			{
				yaml_parser_t* parser;
				~Cleanup()
				{
					yaml_parser_delete(parser);
				}
			} cleanup{&parser};
			yaml_parser_set_input_string(&parser, reinterpret_cast<unsigned char const*>(bytes->data()), bytes->size());
			for (unsigned index = 0;; ++index)
			{
				Reader reader;
				if (!yaml_parser_load(&parser, &reader.doc))
					return std::unexpected("invalid YAML at line " + std::to_string(parser.problem_mark.line + 1));
				Node root{reader, yaml_document_get_root_node(&reader.doc)};
				if (!root.value)
				{
					if (!index) return std::unexpected("empty YAML document");
					return index;
				}
				if (index >= 32) return std::unexpected("too many documents");
				for (auto* n = reader.doc.nodes.start; n != reader.doc.nodes.top; ++n)
				{
					if (n->type != YAML_MAPPING_NODE) continue;
					std::set<std::string_view> keys;
					auto& pairs = n->data.mapping.pairs;
					if (pairs.top - pairs.start > 64) return std::unexpected("too many fields");
					for (auto* p = pairs.start; p != pairs.top; ++p)
						if (!keys.insert(root.at(p->key).scalar()).second) return std::unexpected("duplicate YAML key");
				}
				accept(root, index);
				if (!reader.error.empty()) return std::unexpected(std::move(reader.error));
			}
		}
	} // namespace

	Parsed<FormaLoadout> configuration(std::string const& path)
	{
		FormaLoadout result;
		auto count = read(path,
			[&](Node root, unsigned index)
			{
				if (index) root.reject("use one configuration per file");
				else result = loadout(root);
			});
		if (!count) return std::unexpected(count.error());
		return result;
	}

	Parsed<std::vector<Sheet>> documents(std::string const& path)
	{
		std::vector<Sheet> sheets;
		auto count = read(path,
			[&](Node root, unsigned)
			{
				auto& sheet = sheets.emplace_back();
				sheet.origin = path;
				if (root["item"].value && root["item"].value->type == YAML_MAPPING_NODE) source(sheet, loadout(root));
				else report(sheet, root);
			});
		if (!count) return std::unexpected(count.error());
		return sheets;
	}
} // namespace retinue::cli::forma
