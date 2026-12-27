module;
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <yyjson.h>

module retinue.wfgui.app:snapshot_p;
import :builds;

namespace retinue::wfgui::snapshot
{
	namespace
	{
		using Value = yyjson_val*;
		auto parse(std::string const& document)
		{
			return std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>(
				yyjson_read(document.data(), document.size(), 0), yyjson_doc_free);
		}
		Value get(Value row, char const* key)
		{
			return yyjson_obj_get(row, key);
		}
		std::string field(Value row, char const* key)
		{
			auto* p = yyjson_get_str(get(row, key));
			return p ? p : "";
		}
		std::optional<unsigned> number(Value row, char const* key)
		{
			auto* v = get(row, key);
			if (!yyjson_is_uint(v) || yyjson_get_uint(v) > UINT32_MAX) return {};
			return unsigned(yyjson_get_uint(v));
		}
		std::string polarity(Value row)
		{
			static constexpr std::array names{
				"none", "madurai", "vazarin", "naramon", "zenurik", "penjaga", "unknown", "unairu", "umbral", "omni"};
			auto index = number(row, "polarity");
			if (index) return *index < names.size() ? names[*index] : "unknown";
			return field(row, "polarity");
		}
		void layout(Value source, std::string& kind, std::vector<service::GearDetail::Slot>& out)
		{
			auto* shape = get(source, "topology");
			kind = field(shape, "layout_class");
			if (kind.empty()) kind = field(source, "class");
			auto regions = yyjson_arr_iter_with(get(shape, "regions"));
			while (auto* region = yyjson_arr_iter_next(&regions))
			{
				auto slots = yyjson_arr_iter_with(get(region, "slots"));
				while (auto* row = yyjson_arr_iter_next(&slots))
				{
					// Source builds can address a slot by ID alone.
					auto id = field(row, "id");
					if (!id.empty())
						out.emplace_back(std::move(id), number(row, "player_index").value_or(UINT32_MAX),
							field(row, "role"), "", !yyjson_is_false(get(row, "unlocked")),
							yyjson_is_true(get(row, "planner")));
				}
			}
			auto polarities = yyjson_arr_iter_with(get(source, "effective_polarities"));
			while (auto* row = yyjson_arr_iter_next(&polarities))
			{
				auto it = std::ranges::find(out, field(row, "slot_id"), &service::GearDetail::Slot::id);
				if (it != out.end()) it->polarity = polarity(row);
			}
		}
		SavedMember decode(
			Value row, std::vector<service::GearDetail::Slot> const& slots, std::string const& fallback_layout = {})
		{
			SavedMember result{field(row, "id"), field(row, "name"), {}, {}};
			auto* snapshot = get(row, "snapshot");
			result.player_config = field(row, "kind") == "player_config";
			auto* metadata = get(snapshot, "metadata");
			result.notes = field(metadata, "description");
			result.author = field(get(metadata, "author"), "username");
			layout(get(snapshot, "presentation"), result.layout, result.slots);
			auto& positions = result.slots.empty() ? slots : result.slots;
			auto& kind = result.layout.empty() ? fallback_layout : result.layout;
			// Earlier exports stored explicit slot indices; newer observations use array order.
			auto* shards = get(snapshot, "shard_slots");
			if (yyjson_is_arr(shards) && (kind == "warframe" || (kind.empty() && yyjson_arr_size(shards))))
			{
				result.shards.resize(5);
				auto entries = yyjson_arr_iter_with(shards);
				unsigned i = 0;
				while (auto* entry = yyjson_arr_iter_next(&entries))
				{
					auto index = number(entry, "index").value_or(i++);
					if (index >= result.shards.size()) continue;
					result.shards[index] =
						yyjson_is_str(entry) ? yyjson_get_str(entry) : field(get(entry, "upgrade"), "UpgradeType");
				}
			}
			auto* overrides = get(get(snapshot, "config"), "ability_override");
			if (auto name = field(overrides, "Ability"); !name.empty()) result.abilities.push_back(name);
			auto abilities = yyjson_arr_iter_with(overrides);
			while (auto* ability = yyjson_arr_iter_next(&abilities))
			{
				if (yyjson_is_str(ability) && yyjson_get_len(ability))
					result.abilities.emplace_back(yyjson_get_str(ability));
			}
			auto* list = get(get(snapshot, "config"), "upgrade_slots");
			if (!list) list = get(get(snapshot, "presentation"), "upgrades");
			auto items = yyjson_arr_iter_with(list);
			while (auto* mod = yyjson_arr_iter_next(&items))
			{
				auto& card = result.mods.emplace_back();
				card.item = field(mod, "item_type");
				if (card.item.empty()) card.item = field(mod, "canonical_id");
				card.name = field(mod, "name");
				if (card.name.empty()) card.name = card.item.substr(card.item.find_last_of('/') + 1);
				card.variant = field(mod, "mod_variant");
				card.rarity = field(mod, "rarity");
				card.image = field(get(mod, "asset"), "image_name");
				card.compatibility = field(mod, "compat_name");
				card.limit = number(mod, "max_rank");
				auto effects = yyjson_arr_iter_with(get(mod, "effects"));
				while (auto* entry = yyjson_arr_iter_next(&effects))
				{
					if (!yyjson_is_str(entry)) continue;
					if (!card.effects.empty()) card.effects += '\n';
					card.effects += yyjson_get_str(entry);
				}
				card.polarity = polarity(mod);
				if (card.polarity.empty()) card.polarity = field(mod, "mod_polarity");
				card.slot = field(mod, "topology_slot");
				card.position = number(mod, "slot");
				if (auto pos = number(mod, "source_slot"); !card.position && pos && *pos) card.position = *pos - 1;
				if (card.slot.empty() && card.position && *card.position != UINT32_MAX)
				{
					auto it = std::ranges::find(positions, *card.position, &service::GearDetail::Slot::position);
					if (it != positions.end()) card.slot = it->id;
				}
				card.rank = number(mod, "rank");
				card.arcane = field(mod, "kind") == "arcane" || field(mod, "role") == "arcane" ||
				              card.slot.starts_with("arcane-") ||
				              card.item.starts_with("/Lotus/Upgrades/CosmeticEnhancers/");
				card.cost = number(mod, "cost");
				if (!card.cost) card.cost = number(mod, "drain");
				auto* base = get(mod, "base_drain");
				if (!card.cost && yyjson_is_int(base) && (!yyjson_is_uint(base) || yyjson_get_uint(base) <= 512) &&
					card.rank && *card.rank <= 128)
				{
					auto n = yyjson_get_sint(base);
					if (n >= -512 && n <= 512) card.cost = unsigned(std::abs(n)) + *card.rank;
				}
			}
			return result;
		}
	} // namespace

	std::vector<service::GearDetail::Slot> target(std::string const& document, BuildGroup const& group)
	{
		auto doc = parse(document);
		if (!doc) return {};
		auto* base = yyjson_doc_get_root(doc.get());
		if (field(base, "instance_id") != group.baseline || field(base, "definition_id") != group.info.definition)
			return {};
		std::string kind;
		std::vector<service::GearDetail::Slot> slots;
		layout(base, kind, slots);
		return slots;
	}

	std::optional<SavedMember> member(std::string const& document, std::vector<service::GearDetail::Slot> const& slots)
	{
		auto doc = parse(document);
		if (!doc || !yyjson_is_obj(yyjson_doc_get_root(doc.get()))) return {};
		return decode(yyjson_doc_get_root(doc.get()), slots);
	}

	std::shared_ptr<BuildGroup> group(service::Builds::Group info)
	{
		auto doc = parse(info.document);
		if (!doc) return {};
		auto* root = yyjson_doc_get_root(doc.get());
		auto* rows = get(root, "members");
		if (!yyjson_is_arr(rows)) return {};
		auto out = std::make_shared<BuildGroup>();
		out->info = std::move(info);
		auto* opts = get(root, "options");
		auto& settings = out->options;
		settings.preserve = yyjson_is_true(get(opts, "preserve_source_slots"));
		settings.omni = yyjson_is_true(get(opts, "allow_omni"));
		settings.prefer = yyjson_is_true(get(opts, "prefer_omni"));
		settings.umbral = yyjson_is_true(get(opts, "allow_umbral_forma"));
		if (auto cap = number(opts, "max_forma")) settings.budget = std::to_string(*cap);
		auto* base = get(root, "baseline");
		out->baseline = field(base, "instance_id");
		layout(base, out->layout, out->slots);
		out->capacity = number(base, "capacity").value_or(0);
		if (yyjson_is_true(get(get(base, "features"), "double_capacity"))) out->capacity *= 2;
		auto members = yyjson_arr_iter_with(rows);
		struct Occurrences
		{
			unsigned total{}, ordinal{};
		};
		std::map<std::string, Occurrences> names;
		while (auto* member = yyjson_arr_iter_next(&members))
		{
			auto& row = out->members.emplace_back(decode(member, out->slots, out->layout));
			if (row.name.empty()) row.name = row.player_config ? "Configuration" : "Untitled build";
			++names[row.name].total;
		}
		// Saved revisions can share a name. Number duplicates in group order,
		// not by digest, and leave the document used for edits untouched.
		for (auto& row : out->members)
		{
			auto& count = names[row.name];
			if (count.total > 1) row.name = std::to_string(++count.ordinal) + ". " + row.name;
		}
		return out;
	}
	std::optional<std::string> encode(BuildGroup const& group, BuildOptions const& options)
	{
		unsigned cap{};
		if (!options.budget.empty())
		{
			auto end = options.budget.data() + options.budget.size();
			auto n = std::from_chars(options.budget.data(), end, cap);
			if (n.ec != std::errc{} || n.ptr != end || cap > 65535) return {};
		}
		auto doc = parse(group.info.document);
		if (!doc) return {};
		auto* before = get(yyjson_doc_get_root(doc.get()), "options");
		std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> copy(
			yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
		auto* d = copy.get();
		if (!d) return {};
		auto* out = yyjson_is_obj(before) ? yyjson_val_mut_copy(d, before) : yyjson_mut_obj(d);
		for (auto key : {"preserve_source_slots", "allow_omni", "prefer_omni", "allow_umbral_forma", "max_forma"})
			yyjson_mut_obj_remove_key(out, key);
		if (!yyjson_mut_obj_add_bool(d, out, "preserve_source_slots", options.preserve) ||
			!yyjson_mut_obj_add_bool(d, out, "allow_omni", options.omni) ||
			!yyjson_mut_obj_add_bool(d, out, "prefer_omni", options.omni && options.prefer) ||
			!yyjson_mut_obj_add_bool(d, out, "allow_umbral_forma", options.umbral) ||
			(!options.budget.empty() && !yyjson_mut_obj_add_uint(d, out, "max_forma", cap)))
			return {};
		std::unique_ptr<char, decltype(&std::free)> encoded(yyjson_mut_val_write(out, 0, nullptr), std::free);
		if (!encoded) return {};
		return std::string(encoded.get());
	}
} // namespace retinue::wfgui::snapshot
