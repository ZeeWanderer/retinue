module;
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <set>
#include <utility>
#include <variant>
#include <vector>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		void write_foundry(wire::Foundry& out, Foundry const& page)
		{
			write_cursor(out.mutable_cursor(), page.cursor);
			if (page.base) write_cursor(out.mutable_base(), *page.base);
			out.set_observed(page.observed);
			out.set_offline_at_ms(page.offline_at_ms);
			if (page.covered) out.set_covered(*page.covered);
			if (page.catalog)
			{
				for (auto& material : page.catalog->materials) out.add_materials(material);
				for (auto& item : page.catalog->items)
				{
					auto* recipe = out.add_recipes();
					recipe->set_id(item.id);
					recipe->set_result(item.result);
					for (auto pair : item.parts)
					{
						auto* part = recipe->add_parts();
						part->set_index(pair.index);
						part->set_required(pair.required);
					}
				}
			}
			for (auto row : page.balances)
			{
				auto* entry = out.add_balances();
				entry->set_index(row.index);
				entry->set_owned(row.owned);
			}
		}

		Result<Foundry> read_foundry(wire::Foundry& in)
		{
			Foundry data{cursor(in.cursor()), {}, in.observed(), {}, {}};
			if (in.has_covered()) data.covered = in.covered();
			data.offline_at_ms = in.offline_at_ms();
			if (in.has_base())
			{
				if (in.materials_size() || in.recipes_size()) return fail(Errc::decode, "catalog in foundry delta");
				data.base = cursor(in.base());
			}
			else
			{
				auto catalog = std::make_shared<Recipes>();
				for (auto& material : *in.mutable_materials())
				{
					if (material.empty()) return fail(Errc::decode, "missing foundry material");
					catalog->materials.push_back(std::move(material));
				}
				for (auto& recipe : *in.mutable_recipes())
				{
					if (recipe.id().empty() || recipe.result().empty())
						return fail(Errc::decode, "invalid foundry recipe");
					auto& row = catalog->items.emplace_back(
						std::move(*recipe.mutable_id()), std::move(*recipe.mutable_result()));
					for (auto& part : recipe.parts())
					{
						if (!part.required() || part.index() >= catalog->materials.size())
							return fail(Errc::decode, "invalid foundry ingredient");
						row.parts.push_back({part.index(), part.required()});
					}
				}
				data.catalog = std::move(catalog);
			}
			for (auto& balance : in.balances()) data.balances.push_back({balance.index(), balance.owned()});
			return data;
		}
	} // namespace

	void write(wire::Request& out, WatchFoundry const& watch)
	{
		write_cursor(out.mutable_watch_foundry()->mutable_applied(), watch.applied);
	}

	void write(wire::Request& out, WatchPlayer const& watch)
	{
		auto* msg = out.mutable_watch_player();
		write_cursor(msg->mutable_applied(), watch.applied);
		msg->set_view(wire::WatchPlayer::View(watch.view));
	}

	void write(wire::Request& out, ObserveStock const& stock)
	{
		auto* msg = out.mutable_observe_stock();
		msg->set_sequence(stock.sequence);
		msg->set_part(stock.part);
		msg->set_more(stock.more);
		msg->set_baseline(stock.baseline);
		msg->set_inventory_source(stock.inventory_source);
		msg->set_native_source(stock.native_source);
		if (stock.profile) write_profile(*msg->mutable_profile(), *stock.profile);
		msg->set_instances_observed(stock.has_instances);
		msg->set_upgrades_observed(stock.has_upgrades);
		for (auto& upgrade : stock.upgrades)
		{
			auto* row = msg->add_upgrades();
			row->set_item(upgrade.item);
			if (upgrade.rank) row->set_rank(*upgrade.rank);
			row->set_owned(upgrade.owned);
		}
		for (auto& row : stock.instances) write_instance(*msg->add_instances(), row);
		for (auto& item : stock.equipment)
		{
			auto* row = msg->add_equipment();
			row->set_item(item.item);
			row->set_owned(item.owned);
			row->set_xp(item.xp);
			row->set_subsumed(item.subsumed);
			row->set_incarnon(item.incarnon);
			row->set_shards(item.shards);
		}
		for (auto& item : stock.counts)
		{
			auto* count = msg->add_counts();
			count->set_item(item.item);
			count->set_owned(item.owned);
		}
	}

	static std::expected<Request, Response> read_inventory(wire::Request& in, bool snapshot)
	{
		auto reject = [&](Fault error)
		{
			return std::unexpected(Response{in.id(), std::unexpected(error)});
		};
		if (in.has_read_gear())
		{
			auto& msg = in.read_gear();
			auto mark = cursor(msg.expected());
			if (msg.instance().empty() || !bounded(msg.instance(), 256) || !mark.epoch || !mark.revision ||
				msg.snapshot() >= 32)
				return reject(Fault::invalid);
			ReadGear read{mark, msg.instance(), {}};
			if (msg.has_snapshot()) read.snapshot = msg.snapshot();
			return Request{in.id(), std::move(read)};
		}
		if (in.has_read_upgrade_cards())
		{
			auto& msg = in.read_upgrade_cards();
			if (!msg.keys_size() || msg.keys_size() > 64) return reject(Fault::invalid);
			ReadUpgradeCards op;
			for (auto& key : msg.keys())
			{
				auto parsed = read_key(key);
				if (!parsed) return reject(Fault::invalid);
				op.keys.push_back(std::move(*parsed));
			}
			return Request{in.id(), std::move(op)};
		}
		if (in.has_read_upgrades())
		{
			auto& msg = in.read_upgrades();
			auto expected = cursor(msg.expected());
			if (!expected.epoch || !expected.revision) return reject(Fault::invalid);
			return Request{in.id(), ReadUpgrades{expected, msg.arcanes()}};
		}
		if (in.has_read_mastery())
		{
			auto expected = cursor(in.read_mastery().arsenal());
			if (!expected.epoch || !expected.revision) return reject(Fault::invalid);
			return Request{in.id(), ReadMastery{expected}};
		}
		if (in.has_watch_arsenal()) return Request{in.id(), WatchArsenal{cursor(in.watch_arsenal().applied())}};
		if (in.has_watch_player())
		{
			auto& msg = in.watch_player();
			auto applied = cursor(msg.applied());
			if (bool(applied.epoch) != bool(applied.revision) || !wire::WatchPlayer::View_IsValid(msg.view()))
				return reject(Fault::invalid);
			return Request{in.id(), WatchPlayer{applied, WatchPlayer::View(msg.view())}};
		}
		if (in.has_watch_foundry()) return Request{in.id(), WatchFoundry{cursor(in.watch_foundry().applied())}};
		if (in.has_observe_stock())
		{
			auto& msg = *in.mutable_observe_stock();
			if (!msg.sequence() || msg.part() >= 640 || msg.baseline() > msg.sequence() ||
				(!msg.baseline() && (msg.equipment_size() || msg.instances_observed() || msg.instances_size() ||
										msg.upgrades_observed() || msg.upgrades_size())) ||
				(msg.part() && (msg.instances_observed() || msg.upgrades_observed())) ||
				msg.instances_size() > (snapshot ? 8192 : 512) ||
				(!msg.baseline() && (!msg.inventory_source().empty() || !msg.native_source().empty())) ||
				msg.upgrades_size() > 32768 ||
				(msg.more() && !msg.counts_size() && !msg.equipment_size() && !msg.instances_size() &&
					!msg.upgrades_size() && msg.inventory_source().empty() && msg.native_source().empty()))
				return reject(Fault::invalid);
			ObserveStock batch{msg.sequence(), msg.part(), msg.more(), {}};
			batch.baseline = msg.baseline();
			batch.inventory_source = std::move(*msg.mutable_inventory_source());
			batch.native_source = std::move(*msg.mutable_native_source());
			batch.has_instances = msg.instances_observed();
			batch.has_upgrades = msg.upgrades_observed();
			batch.upgrades.reserve(msg.upgrades_size());
			for (auto& row : *msg.mutable_upgrades())
			{
				if (row.item().empty() || !bounded(row.item(), 1024) || row.rank() > 128 || !row.owned())
					return reject(Fault::invalid);
				auto& item = batch.upgrades.emplace_back(std::move(*row.mutable_item()), std::nullopt, row.owned());
				if (row.has_rank()) item.rank = row.rank();
			}
			for (auto& item : msg.instances())
			{
				auto instance = read_instance(item);
				if (!instance) return reject(Fault::invalid);
				batch.instances.push_back(std::move(*instance));
			}
			if (msg.has_profile() && (msg.part() || !msg.baseline() || !(batch.profile = read_profile(msg.profile()))))
				return reject(Fault::invalid);
			batch.equipment.reserve(msg.equipment_size());
			for (auto& item : *msg.mutable_equipment())
			{
				if (item.item().empty() || item.item().size() > 1024 || item.item().contains('\0'))
					return reject(Fault::invalid);
				batch.equipment.push_back({std::move(*item.mutable_item()), item.owned(), item.xp(), item.subsumed(),
					item.incarnon(), item.shards()});
			}
			batch.counts.reserve(msg.counts_size());
			for (auto& item : *msg.mutable_counts())
			{
				if (item.item().empty() || item.item().size() > 1024 || item.item().contains('\0'))
					return reject(Fault::invalid);
				batch.counts.push_back({std::move(*item.mutable_item()), item.owned()});
			}
			return Request{in.id(), std::move(batch)};
		}
		return reject(Fault::invalid);
	}

	std::expected<Request, Response> inventory_request(wire::Request& in)
	{
		return read_inventory(in, false);
	}

	namespace
	{
		bool complete_snapshot(ObserveStock const& batch)
		{
			return batch.sequence == 1 && batch.baseline == 1 && !batch.part && !batch.more &&
			       (!batch.inventory_source.empty() || (batch.profile && !batch.equipment.empty()));
		}
	} // namespace

	std::string encode_inventory(SavedInventory const& data)
	{
		if (!data.observed_at_ms || !complete_snapshot(data.stock)) return {};
		wire::SavedInventory snapshot;
		snapshot.set_version(1);
		snapshot.set_observed_at_ms(data.observed_at_ms);
		snapshot.set_sources(data.sources);
		wire::Request fields;
		write(fields, data.stock);
		snapshot.mutable_stock()->Swap(fields.mutable_observe_stock());
		if (snapshot.ByteSizeLong() > max_inventory_file) return {};
		return snapshot.SerializeAsString();
	}

	std::optional<SavedInventory> decode_inventory(std::string const& bytes)
	{
		wire::SavedInventory snapshot;
		if (bytes.empty() || bytes.size() > max_inventory_file || !snapshot.ParseFromString(bytes) ||
			snapshot.version() != 1 || !snapshot.observed_at_ms() || !snapshot.has_stock())
			return {};
		wire::Request fields;
		fields.mutable_observe_stock()->Swap(snapshot.mutable_stock());
		auto result = read_inventory(fields, true);
		if (!result) return {};
		auto& stock = std::get<ObserveStock>(result->operation);
		if (!complete_snapshot(stock)) return {};
		if (snapshot.sources().size() > 16384) return {};
		return SavedInventory{snapshot.observed_at_ms(), std::move(stock), std::move(*snapshot.mutable_sources())};
	}

	void write(wire::Response& out, StockReceipt const& receipt)
	{
		auto* ack = out.mutable_stock_receipt();
		ack->set_sequence(receipt.sequence);
		ack->set_part(receipt.part);
		ack->set_published(receipt.published);
	}

	void write(wire::Response& out, Foundry const& page)
	{
		write_foundry(*out.mutable_foundry(), page);
	}

	Result<Response> inventory_response(wire::Response& in)
	{
		if (in.has_stock_receipt())
		{
			auto& ack = in.stock_receipt();
			return Response{in.id(), StockReceipt{ack.sequence(), ack.part(), ack.published()}};
		}
		if (in.has_foundry())
		{
			auto page = read_foundry(*in.mutable_foundry());
			if (!page) return std::unexpected(page.error());
			return Response{in.id(), std::move(*page)};
		}
		return fail(Errc::decode, "invalid inventory response");
	}

	std::string encode_foundry(Foundry const& page)
	{
		wire::Response out;
		write_foundry(*out.mutable_foundry(), page);
		std::string body;
		if (out.ByteSizeLong() > max_reply - 16 || !out.SerializeToString(&body)) return {};
		return body;
	}
} // namespace retinue::service
