module;
#include <cstdint>
#include <expected>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	void write_profile(wire::PlayerProfile& dst, PlayerProfile const& src)
	{
		dst.set_name(src.name);
		dst.set_region(src.region);
		if (src.level) dst.set_level(*src.level);
		if (src.credits) dst.set_credits(*src.credits);
		if (src.platinum) dst.set_platinum(*src.platinum);
		if (src.personal_platinum) dst.set_personal_platinum(*src.personal_platinum);
		if (src.trades) dst.set_trades(*src.trades);
		if (src.focus) dst.set_focus(*src.focus);
		if (src.endo) dst.set_endo(*src.endo);
		for (auto& recipe : src.pending) dst.add_pending(recipe);
	}

	std::optional<PlayerProfile> read_profile(wire::PlayerProfile const& src)
	{
		if (!bounded(src.name(), 256) || !bounded(src.region(), 512) || src.level() > 256 || src.pending_size() > 256)
			return {};
		PlayerProfile dst;
		dst.name = src.name();
		dst.region = src.region();
		if (src.has_level()) dst.level = src.level();
		if (src.has_credits()) dst.credits = src.credits();
		if (src.has_platinum()) dst.platinum = src.platinum();
		if (src.has_personal_platinum()) dst.personal_platinum = src.personal_platinum();
		if (src.has_trades()) dst.trades = src.trades();
		if (src.has_focus()) dst.focus = src.focus();
		if (src.has_endo()) dst.endo = src.endo();
		for (auto& recipe : src.pending())
		{
			if (recipe.empty() || !bounded(recipe, 1024)) return {};
			dst.pending.push_back(recipe);
		}
		return dst;
	}

	void write(wire::Request& out, WatchArsenal const& op)
	{
		write_cursor(out.mutable_watch_arsenal()->mutable_applied(), op.applied);
	}

	std::optional<UpgradeKey> read_key(wire::UpgradeKey const& row)
	{
		if (row.item().empty() || !bounded(row.item(), 1024) || row.rank() > 128) return {};
		UpgradeKey key{row.item(), {}, row.arcane()};
		if (row.has_rank()) key.rank = row.rank();
		return key;
	}

	static void write_key(wire::UpgradeKey* dst, UpgradeKey const& key)
	{
		dst->set_item(key.item);
		dst->set_arcane(key.arcane);
		if (key.rank) dst->set_rank(*key.rank);
	}
	void write(wire::Request& out, ReadUpgradeCards const& op)
	{
		auto* msg = out.mutable_read_upgrade_cards();
		for (auto& key : op.keys) write_key(msg->add_keys(), key);
	}
	void write(wire::Response& out, UpgradeCards const& page)
	{
		auto* msg = out.mutable_upgrade_cards();
		for (auto& card : page.cards)
		{
			auto* row = msg->add_cards();
			write_key(row->mutable_key(), card.key);
			row->set_name(card.name);
			row->set_rarity(card.rarity);
			row->set_compatibility(card.compatibility);
			row->set_image(card.image);
			row->set_polarity(card.polarity);
			if (card.limit) row->set_limit(*card.limit);
			row->set_effects(card.effects);
			row->set_variant(card.variant);
		}
	}

	void write(wire::Request& out, ReadUpgrades const& op)
	{
		auto* msg = out.mutable_read_upgrades();
		write_cursor(msg->mutable_expected(), op.expected);
		msg->set_arcanes(op.arcanes);
	}

	void write(wire::Response& out, UpgradeInventory const& page)
	{
		auto* msg = out.mutable_upgrade_inventory();
		write_cursor(msg->mutable_cursor(), page.cursor);
		msg->set_arcanes(page.arcanes);
		msg->set_loadouts_observed(page.loadouts_observed);
		for (auto& item : page.items)
		{
			auto* row = msg->add_items();
			row->set_id(item.id);
			row->set_item(item.item);
			row->set_name(item.name);
			row->set_image(item.image);
			row->set_owned(item.owned);
			if (item.rank) row->set_rank(*item.rank);
			if (item.limit) row->set_limit(*item.limit);
			for (auto& name : item.equipped_in) row->add_equipped_in(name);
		}
	}

	void write(wire::Response& out, Arsenal const& page)
	{
		auto* msg = out.mutable_arsenal();
		write_cursor(msg->mutable_cursor(), page.cursor);
		msg->set_version(page.version);
		msg->set_observed(page.observed);
		msg->set_equipment_observed(page.equipment_observed);
		msg->set_offline_at_ms(page.offline_at_ms);
		if (page.upgrades.revision) write_cursor(msg->mutable_upgrades(), page.upgrades);
		if (page.instances.revision) write_cursor(msg->mutable_instances(), page.instances);
		if (page.profile) write_profile(*msg->mutable_profile(), *page.profile);
		for (auto& item : page.items)
		{
			auto* row = msg->add_items();
			row->set_id(item.id);
			row->set_name(item.name);
			row->set_category(item.category);
			row->set_type(item.type);
			row->set_image(item.image);
			row->set_prime(item.prime);
			row->set_mastery(item.mastery);
			row->set_rank_limit(item.rank_limit);
			row->set_mastery_per_rank(item.mastery_per_rank);
			row->set_owned(item.owned);
			row->set_rank(item.rank);
			row->set_subsumed(item.subsumed);
			row->set_pending(item.pending);
			row->set_ingredient(item.ingredient);
			row->set_incarnon(item.incarnon);
			row->set_shards(item.shards);
			row->set_complete_sets(item.complete_sets);
			row->set_relic_probability(item.relic_probability);
			if (item.vaulted) row->set_vaulted(*item.vaulted);
			for (auto& part : item.components)
			{
				auto* dst = row->add_components();
				dst->set_id(part.id);
				dst->set_name(part.name);
				dst->set_image(part.image);
				dst->set_slug(part.slug);
				dst->set_required(part.required);
				dst->set_owned(part.owned);
				dst->set_blueprints(part.blueprints);
				dst->set_allocated(part.allocated);
				for (auto& recipe : part.recipes) dst->add_recipes(recipe);
				dst->set_relic_probability(part.relic_probability);
				dst->set_tradable(part.tradable);
				dst->set_relic_drop(part.relic_drop);
			}
		}
		for (auto& item : page.stacks)
		{
			auto* row = msg->add_stacks();
			row->set_id(item.id);
			row->set_name(item.name);
			row->set_category(item.category);
			row->set_image(item.image);
			row->set_slug(item.slug);
			row->set_owned(item.owned);
		}
	}

	void write(wire::Request& out, ReadMastery const& op)
	{
		write_cursor(out.mutable_read_mastery()->mutable_arsenal(), op.arsenal);
	}

	void write(wire::Response& out, MasterySummary const& page)
	{
		auto* msg = out.mutable_mastery_summary();
		write_cursor(msg->mutable_arsenal(), page.arsenal);
		if (page.rank)
		{
			msg->mutable_rank()->set_current(page.rank->current);
			msg->mutable_rank()->set_required(page.rank->required);
		}
		if (page.railjack) msg->set_railjack(*page.railjack);
		if (page.duviri) msg->set_duviri(*page.duviri);
		if (auto& chart = page.chart)
		{
			auto* row = msg->mutable_chart();
			row->set_normal(chart->normal);
			row->set_steel(chart->steel);
			row->set_junctions(chart->junctions);
			row->set_steel_junctions(chart->steel_junctions);
			if (chart->nodes_total) row->set_nodes_total(*chart->nodes_total);
			if (chart->junctions_total) row->set_junctions_total(*chart->junctions_total);
			row->set_version(chart->version);
		}
	}

	Result<Response> arsenal_response(wire::Response& in)
	{
		if (in.has_mastery_summary())
		{
			auto& msg = in.mastery_summary();
			MasterySummary page{cursor(msg.arsenal())};
			if (!page.arsenal.epoch || !page.arsenal.revision || (msg.has_rank() && !msg.rank().required()) ||
				msg.railjack() > 50 || msg.duviri() > 40)
				return fail(Errc::decode, "invalid mastery totals");
			if (msg.has_rank()) page.rank.emplace(msg.rank().current(), msg.rank().required());
			if (msg.has_railjack()) page.railjack = msg.railjack();
			if (msg.has_duviri()) page.duviri = msg.duviri();
			if (msg.has_chart())
			{
				auto& src = msg.chart();
				auto& chart = page.chart.emplace();
				chart.normal = src.normal();
				chart.steel = src.steel();
				chart.junctions = src.junctions();
				chart.steel_junctions = src.steel_junctions();
				chart.version = src.version();
				if (src.has_nodes_total()) chart.nodes_total = src.nodes_total();
				if (src.has_junctions_total()) chart.junctions_total = src.junctions_total();
				if (chart.steel > chart.normal || chart.steel_junctions > chart.junctions ||
					(chart.nodes_total && chart.normal > *chart.nodes_total) ||
					(chart.junctions_total && chart.junctions > *chart.junctions_total))
					return fail(Errc::decode, "invalid chart totals");
			}
			return Response{in.id(), page};
		}
		if (in.has_upgrade_cards())
		{
			auto& msg = in.upgrade_cards();
			if (msg.cards_size() > 64) return fail(Errc::decode, "invalid card count");
			UpgradeCards page;
			for (auto& row : msg.cards())
			{
				auto key = read_key(row.key());
				if (!key || !bounded(row.name(), 1024) || !bounded(row.image(), 1024) ||
					!bounded(row.compatibility(), 1024) || !bounded(row.rarity(), 1024) ||
					!bounded(row.polarity(), 1024) || !bounded(row.variant(), 64) || row.limit() > 128 ||
					!bounded(row.effects(), 4096) || (!key->rank && !row.effects().empty()))
					return fail(Errc::decode, "invalid card metadata");
				auto& item = page.cards.emplace_back(std::move(*key), row.name(), row.rarity(), row.compatibility(),
					row.image(), row.polarity(), std::nullopt, row.effects(), row.variant());
				if (row.has_limit()) item.limit = row.limit();
			}
			return Response{in.id(), std::move(page)};
		}
		if (in.has_upgrade_inventory())
		{
			auto& msg = in.upgrade_inventory();
			UpgradeInventory page{cursor(msg.cursor()), msg.arcanes(), msg.loadouts_observed(), {}};
			if (!page.cursor.epoch || !page.cursor.revision || msg.items_size() > 32768)
				return fail(Errc::decode, "invalid upgrade inventory");
			std::set<std::string_view> seen;
			for (auto& row : msg.items())
			{
				if (row.id().empty() || !bounded(row.id(), 1028) || row.item().empty() || !bounded(row.item(), 1024) ||
					!seen.insert(row.id()).second || !row.owned() || row.rank() > 128 || row.limit() > 128 ||
					row.name().empty() || !bounded(row.name(), 512) || !bounded(row.image(), 512) ||
					(!page.loadouts_observed && row.equipped_in_size()) || row.equipped_in_size() > 8192)
					return fail(Errc::decode, "invalid upgrade row");
				auto& item = page.items.emplace_back();
				item.id = row.id();
				item.item = row.item();
				item.name = row.name();
				item.image = row.image();
				item.owned = row.owned();
				if (row.has_rank()) item.rank = row.rank();
				if (row.has_limit()) item.limit = row.limit();
				item.equipped_in.assign(row.equipped_in().begin(), row.equipped_in().end());
			}
			return Response{in.id(), std::move(page)};
		}
		auto& src = in.arsenal();
		auto invalid = []
		{
			return fail(Errc::decode, "invalid arsenal snapshot");
		};
		if (!src.cursor().epoch() || !src.cursor().revision() || src.version().empty() ||
			(!src.observed() && (src.equipment_observed() || src.stacks_size() || src.has_profile())) ||
			src.items_size() > 16384 || src.stacks_size() > 65536)
			return invalid();
		Arsenal page;
		page.cursor = cursor(src.cursor());
		page.version = src.version();
		page.observed = src.observed();
		page.equipment_observed = src.equipment_observed();
		page.offline_at_ms = src.offline_at_ms();
		if (page.offline_at_ms && (!page.equipment_observed || !src.has_profile())) return invalid();
		if (src.has_upgrades())
		{
			page.upgrades = cursor(src.upgrades());
			if (!page.observed || page.upgrades.epoch != page.cursor.epoch || !page.upgrades.revision) return invalid();
		}
		if (src.has_instances())
		{
			page.instances = cursor(src.instances());
			if (!page.observed || page.instances.epoch != page.cursor.epoch || !page.instances.revision)
				return invalid();
		}
		if (src.has_profile() && !(page.profile = read_profile(src.profile()))) return invalid();
		auto probability = [&](double p)
		{
			return p >= 0 && p <= 1 && (src.observed() || p == 0);
		};
		std::set<std::string> keys;
		for (auto& row : src.items())
		{
			if (row.id().empty() || !keys.insert(row.id()).second || row.name().empty() || !row.rank_limit() ||
				row.rank() > row.rank_limit() || row.components_size() > 128 || !probability(row.relic_probability()) ||
				(!page.observed && row.complete_sets()))
				return invalid();
			auto& item = page.items.emplace_back();
			item.id = row.id();
			item.name = row.name();
			item.category = row.category();
			item.type = row.type();
			item.image = row.image();
			item.prime = row.prime();
			item.mastery = row.mastery();
			item.rank_limit = row.rank_limit();
			item.mastery_per_rank = row.mastery_per_rank();
			item.owned = row.owned();
			item.rank = row.rank();
			item.subsumed = row.subsumed();
			item.pending = row.pending();
			item.ingredient = row.ingredient();
			item.incarnon = row.incarnon();
			item.shards = row.shards();
			item.complete_sets = row.complete_sets();
			item.relic_probability = row.relic_probability();
			if (row.has_vaulted()) item.vaulted = row.vaulted();
			for (auto& dst : row.components())
			{
				if (dst.id().empty() || !dst.required() || dst.allocated() > dst.required() ||
					dst.allocated() > dst.owned() || !probability(dst.relic_probability()))
					return invalid();
				auto& part = item.components.emplace_back(dst.id(), dst.name(), dst.image(), dst.slug(), dst.required(),
					dst.owned(), dst.blueprints(), dst.allocated());
				part.recipes.assign(dst.recipes().begin(), dst.recipes().end());
				part.relic_probability = dst.relic_probability();
				part.tradable = dst.tradable();
				part.relic_drop = dst.relic_drop() || part.relic_probability > 0;
			}
		}
		keys.clear();
		for (auto& row : src.stacks())
		{
			if (row.id().empty() || !keys.insert(row.id()).second) return invalid();
			page.stacks.push_back({row.id(), row.name(), row.category(), row.image(), row.slug(), row.owned()});
		}
		return Response{in.id(), std::move(page)};
	}

	std::string encode_arsenal(Arsenal const& page)
	{
		wire::Response out;
		write(out, page);
		std::string result;
		if (out.ByteSizeLong() > max_reply - 16 || !out.SerializeToString(&result)) return {};
		return result;
	}
} // namespace retinue::service
