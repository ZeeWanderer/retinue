module;
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <picosha2.h>
#include <yyjson.h>

module retinue.daemon.warframe.overframe.service;
import retinue.operations;
import retinue.daemon.http;
import retinue.document;
import retinue.daemon.warframe.gear;

namespace retinue::service::overframe
{
	namespace
	{
		using Value = yyjson_val*;
		using Json = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;
		Json decode(HttpResponse const& response)
		{
			auto& data = response.body();
			return {response.status == 200 ? yyjson_read(data.data(), data.size(), 0) : nullptr, yyjson_doc_free};
		}
		Value get(Value row, char const* key)
		{
			return yyjson_obj_get(row, key);
		}
		std::optional<std::uint64_t> number(Value row, char const* key, std::uint64_t max = UINT32_MAX)
		{
			auto* v = get(row, key);
			if (!yyjson_is_uint(v) || yyjson_get_uint(v) > max) return {};
			return yyjson_get_uint(v);
		}
		std::string field(Value row, char const* key, std::size_t max)
		{
			auto* v = get(row, key);
			if (!yyjson_is_str(v) || yyjson_get_len(v) > max) return {};
			std::string text(yyjson_get_str(v), yyjson_get_len(v));
			return text.contains('\0') ? std::string{} : text;
		}

		std::optional<std::uint64_t> equipment_id(Value row)
		{
			// List rows identify equipment through item_data. Detail can carry both.
			auto direct = number(row, "item");
			if (get(row, "item") && !direct) return {};
			if (auto* data = get(row, "item_data"))
			{
				auto nested = number(data, "id");
				if (!nested || (direct && direct != nested)) return {};
				return nested;
			}
			return direct;
		}

		bool summary(Value row, unsigned item, Equipment::Row const& gear, SourceBuilds& out)
		{
			auto id = number(row, "id", INT64_MAX);
			auto forma = number(row, "formas", 65535);
			auto* score = get(row, "score");
			if (!id || !*id || !forma || equipment_id(row) != item || !yyjson_is_int(score) ||
				(yyjson_is_uint(score) && yyjson_get_uint(score) > INT64_MAX) || yyjson_is_true(get(row, "deleted")))
				return false;
			out.rows.emplace_back(*id, gear.definition, field(row, "title", 2048),
				field(get(row, "author"), "username", 256), field(row, "updated", 128), yyjson_get_sint(score),
				unsigned(*forma), field(row, "created", 128));
			return true;
		}

		void present(json::Object row, Upgrade const& mod, unsigned rank)
		{
			row.text("canonical_id", mod.definition);
			row.text("kind", mod.arcane ? "arcane" : "mod");
			row.text("name", mod.name);
			row.text("mod_variant", mod.variant);
			row.text("rarity", mod.rarity);
			row.number("rank", rank);
			if (!mod.polarity.empty()) row.text("mod_polarity", mod.polarity);
			if (mod.limit) row.number("max_rank", *mod.limit);
			if (mod.base)
			{
				row.number("base_drain", *mod.base);
				row.number("cost", *mod.base + rank);
			}
			if (mod.elements)
			{
				auto* values = row.array("elemental_types");
				for (auto& type : *mod.elements) yyjson_mut_arr_add_strcpy(row.doc(), values, type.c_str());
			}
		}

		bool member(SourceBuilds& out, Value raw, Equipment::Row const& item, Catalog const& data)
		{
			auto& build = out.rows.front();
			auto* slots = get(raw, "slots");
			auto rank = number(raw, "item_rank", 256);
			if (!rank || !yyjson_is_arr(slots) || yyjson_arr_size(slots) > item.slots || item.layout == "unknown")
				return false;
			GearDetail topology;
			topology.layout = item.layout;
			if ((item.layout == "primary" || item.layout == "secondary") && item.slots > 10)
				topology.gear.features |= 64;
			resolve_slots(topology, nullptr);
			std::map<unsigned, Value> entries;
			auto it = yyjson_arr_iter_with(slots);
			while (auto* slot = yyjson_arr_iter_next(&it))
			{
				auto index = number(slot, "slot_id", item.slots);
				if (!index || !*index || !entries.emplace(unsigned(*index), slot).second ||
					(get(slot, "build_id") && number(slot, "build_id", INT64_MAX) != build.id))
					return false;
			}

			json::Document doc;
			json::Object root{doc, doc.root};
			root.text("kind", "source_revision");
			root.text("name", build.title);
			auto saved = root.object("snapshot");
			saved.text("definition_id", item.definition);
			auto identity = saved.object("identity");
			identity.text("source", "overframe");
			identity.number("external_id", build.id);
			auto metadata = saved.object("metadata");
			metadata.text("title", build.title);
			metadata.text("description", field(raw, "description", 65536));
			metadata.text("updated_at", build.updated);
			metadata.object("author").text("username", build.author);
			auto content = saved.object("content");
			content.text("item", item.definition);
			content.number("item_rank", *rank);
			auto code = field(raw, "buildstring", 16384);
			if (get(raw, "buildstring") && !yyjson_is_null(get(raw, "buildstring")) &&
				(!yyjson_is_str(get(raw, "buildstring")) || yyjson_get_len(get(raw, "buildstring")) != code.size()))
				return false;
			content.text("buildstring", code);
			auto* records = content.array("slots");
			auto presentation = saved.object("presentation");
			write_topology(presentation, topology, false);
			auto* upgrades = presentation.array("upgrades");
			for (auto [index, slot] : entries)
			{
				auto pos = std::ranges::find(topology.slots, index - 1, &GearDetail::Slot::position);
				if (pos == topology.slots.end()) return false;
				auto dest = content.add(records);
				dest.number("source_slot", index);
				if (get(slot, "polarity") && !yyjson_is_null(get(slot, "polarity")))
				{
					auto polarity = number(slot, "polarity", 255);
					if (!polarity) return false;
					dest.number("polarity", *polarity);
				}
				if (yyjson_is_null(get(slot, "mod"))) continue;
				auto id = number(slot, "mod"), level = number(slot, "rank", 128);
				if (!id || !*id || !level) return false;
				auto m = data.mods->find(unsigned(*id)), r = data.rivens->find(unsigned(*id));
				bool standard = m != data.mods->end();
				if (standard == (r != data.rivens->end())) return false;
				auto& mod = standard ? m->second : r->second;
				if (mod.arcane != (pos->role == "arcane")) return false;
				dest.text("canonical_id", mod.definition);
				dest.number("rank", *level);
				auto row = saved.add(upgrades);
				row.text("topology_slot", pos->id);
				row.number("source_slot", index);
				row.number("external_mod_id", *id);
				present(row, mod, unsigned(*level));
			}
			std::size_t size{};
			std::unique_ptr<char, decltype(&std::free)> bytes(yyjson_mut_val_write(content.node, 0, &size), std::free);
			if (!bytes) return false;
			out.fingerprint = picosha2::hash256_hex_string(bytes.get(), bytes.get() + size);
			saved.text("fingerprint", out.fingerprint);
			out.member_id = std::format("source:overframe:{}:{}", build.id, out.fingerprint);
			root.text("id", out.member_id);
			auto encoded = doc.encode();
			if (!encoded || encoded->size() > max_frame - 2048) return false;
			out.member = std::move(*encoded);
			return true;
		}
	} // namespace

	Answer profile(HttpResponse const& response)
	{
		auto doc = decode(response);
		if (!doc) return std::unexpected(Fault::provider);
		auto* value = yyjson_doc_get_root(doc.get());
		auto id = number(value, "account", INT64_MAX);
		auto name = field(value, "name", 256);
		if (!id || bool(*id) == name.empty()) return std::unexpected(Fault::provider);
		return OverframeProfile{*id, std::move(name)};
	}

	Answer browse(
		HttpResponse const& response, unsigned item, Equipment const& catalog, unsigned limit, std::uint64_t author)
	{
		auto doc = decode(response);
		if (!doc) return std::unexpected(Fault::provider);
		auto* value = yyjson_doc_get_root(doc.get());
		auto count = number(value, "count");
		auto* rows = get(value, "results");
		if (!count || !yyjson_is_arr(rows) || yyjson_arr_size(rows) > limit || yyjson_arr_size(rows) > *count)
			return std::unexpected(Fault::provider);
		SourceBuilds out;
		out.total = unsigned(*count);
		std::set<std::uint64_t> seen;
		auto it = yyjson_arr_iter_with(rows);
		while (auto* row = yyjson_arr_iter_next(&it))
		{
			auto id = equipment_id(row);
			if (!id || (item && *id != item) || (author && number(get(row, "author"), "id", INT64_MAX) != author))
				return std::unexpected(Fault::provider);
			auto gear = catalog.rows.find(unsigned(*id));
			if (gear == catalog.rows.end() || !summary(row, gear->first, gear->second, out) ||
				!seen.insert(out.rows.back().id).second)
				return std::unexpected(Fault::provider);
		}
		return out;
	}

	Answer preview(HttpResponse const& response, std::uint64_t id, Catalog const& data)
	{
		if (response.status == 404) return std::unexpected(Fault::invalid);
		auto doc = decode(response);
		if (!doc) return std::unexpected(Fault::provider);
		auto* raw = yyjson_doc_get_root(doc.get());
		auto item = equipment_id(raw);
		if (!item || number(raw, "id", INT64_MAX) != id) return std::unexpected(Fault::provider);
		auto gear = data.items->rows.find(unsigned(*item));
		SourceBuilds out;
		out.total = 1;
		if (gear == data.items->rows.end() || !summary(raw, gear->first, gear->second, out) ||
			!member(out, raw, gear->second, data))
			return std::unexpected(Fault::provider);
		return out;
	}
} // namespace retinue::service::overframe
