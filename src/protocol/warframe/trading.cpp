module;
#include <cmath>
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
		bool valid_appraisal(Cursor mark, wire::AppraisalScope scope)
		{
			return mark.epoch && mark.revision &&
			       (scope == wire::STACKS || scope == wire::SETS || scope == wire::MASTERY || scope == wire::UPGRADES);
		}
		void write_variant(wire::MarketVariant& dst, MarketVariant const& src)
		{
			if (src.rank) dst.set_rank(*src.rank);
			if (src.charges) dst.set_charges(*src.charges);
			if (src.amber_stars) dst.set_amber_stars(*src.amber_stars);
			if (src.cyan_stars) dst.set_cyan_stars(*src.cyan_stars);
			dst.set_subtype(src.subtype);
		}

		MarketVariant read_variant(wire::MarketVariant const& src)
		{
			MarketVariant dst;
			if (src.has_rank()) dst.rank = src.rank();
			if (src.has_charges()) dst.charges = src.charges();
			if (src.has_amber_stars()) dst.amber_stars = src.amber_stars();
			if (src.has_cyan_stars()) dst.cyan_stars = src.cyan_stars();
			dst.subtype = src.subtype();
			return dst;
		}

		void write_offer(wire::PublicBook::Offer& row, PublicBook::Offer const& order)
		{
			row.set_user(order.user);
			row.set_status(order.status);
			row.set_platinum(order.platinum);
			row.set_quantity(order.quantity);
			row.set_per_trade(order.per_trade);
			write_variant(*row.mutable_variant(), order.variant);
		}

		bool read_offers(std::vector<PublicBook::Offer>& offers, auto const& rows)
		{
			if (rows.size() > 128) return false;
			for (auto& row : rows)
			{
				auto variant = read_variant(row.variant());
				if (!variant.valid() || !bounded(row.user(), 256) || !bounded(row.status(), 32) || !row.platinum() ||
					row.platinum() > 1000000 || !row.quantity() || row.quantity() > 1000000 || !row.per_trade() ||
					row.per_trade() > 6)
					return false;
				offers.emplace_back(
					row.user(), row.status(), row.platinum(), row.quantity(), row.per_trade(), std::move(variant));
			}
			return true;
		}

		void write_info(wire::ListingInfo& dst, ListingInfo const& info)
		{
			dst.set_item_id(info.item_id);
			dst.set_name(info.name);
			dst.set_image(info.image);
			dst.set_bulk_tradable(info.bulk_tradable);
			write_variant(*dst.mutable_limits(), info.limits);
			for (auto& type : info.subtypes) dst.add_subtypes(type);
		}

		bool read_info(wire::ListingInfo const& src, ListingInfo& item)
		{
			if (!bounded(src.item_id(), 128) || !bounded(src.name(), 256) || !bounded(src.image(), 512) ||
				src.subtypes_size() > 64)
				return false;
			item.item_id = src.item_id();
			item.name = src.name();
			item.image = src.image();
			item.limits = read_variant(src.limits());
			item.bulk_tradable = src.bulk_tradable();
			if (!item.limits.valid() || !item.limits.subtype.empty()) return false;
			for (auto& name : src.subtypes())
			{
				if (!market_id(name)) return false;
				item.subtypes.push_back(name);
			}
			return true;
		}

		void write_sale(wire::Sale* row, Sale const& sale)
		{
			row->set_slug(sale.slug);
			row->set_component(sale.component);
			if (sale.platinum) row->set_platinum(*sale.platinum);
			row->set_valid_for_ms(sale.valid_for_ms);
			if (sale.summary)
			{
				auto& summary = *sale.summary;
				auto* dst = row->mutable_summary();
				dst->set_quoted_at(summary.quoted_at);
				if (summary.bid) dst->set_bid(*summary.bid);
				dst->set_sellers(summary.sellers);
				dst->set_buyers(summary.buyers);
				dst->set_cached(summary.cached);
			}
			if (sale.book)
			{
				auto& book = *row->mutable_book();
				write_info(*book.mutable_item(), sale.book->item);
				for (auto& order : sale.book->sell) write_offer(*book.add_sell(), order);
				for (auto& order : sale.book->buy) write_offer(*book.add_buy(), order);
			}
		}

		std::optional<Sale> read_sale(wire::Sale const& row)
		{
			if (!valid_slug(row.slug()) || row.valid_for_ms() > 60000 ||
				(row.has_platinum() && (!row.platinum() || row.platinum() > 1000000)))
				return {};
			Sale value{row.slug(), {}, row.valid_for_ms()};
			if (!row.component().empty() && (!row.has_book() || !bounded(row.component(), 1024))) return {};
			value.component = row.component();
			if (row.has_platinum()) value.platinum = row.platinum();
			if (row.has_summary())
			{
				auto& src = row.summary();
				if (row.has_book() || !src.quoted_at() || src.sellers() > 128 || src.buyers() > 128 ||
					(src.sellers() != 0) != row.has_platinum() || (src.buyers() != 0) != src.has_bid() ||
					(src.has_bid() && (!src.bid() || src.bid() > 1000000)))
					return {};
				auto& dst = value.summary.emplace();
				dst.quoted_at = src.quoted_at();
				if (src.has_bid()) dst.bid = src.bid();
				dst.sellers = src.sellers();
				dst.buyers = src.buyers();
				dst.cached = src.cached();
			}
			if (row.has_book())
			{
				auto& src = row.book();
				auto book = std::make_shared<PublicBook>();
				if (!src.has_item() || !read_info(src.item(), book->item) || !read_offers(book->sell, src.sell()) ||
					!read_offers(book->buy, src.buy()))
					return {};
				value.book = std::move(book);
			}
			return value;
		}
	} // namespace

	void write(wire::Request& out, ReadAppraisals const& read)
	{
		auto* q = out.mutable_read_appraisals();
		write_cursor(q->mutable_arsenal(), read.arsenal);
		q->set_scope(static_cast<wire::AppraisalScope>(read.scope));
		q->set_focus(read.focus);
	}

	void write(wire::Response& out, Appraisals const& data)
	{
		auto* page = out.mutable_appraisals();
		write_cursor(page->mutable_arsenal(), data.arsenal);
		page->set_scope(static_cast<wire::AppraisalScope>(data.scope));
		for (auto& item : data.items)
		{
			auto* row = page->add_items();
			row->set_item(item.item);
			row->set_slug(item.slug);
			row->set_name(item.name);
			row->set_ducats(item.ducats);
			if (item.platinum) row->set_platinum(*item.platinum);
			row->set_valid_for_ms(item.valid_for_ms);
			if (item.mastered) row->set_mastered(*item.mastered);
			if (item.vaulted) row->set_vaulted(*item.vaulted);
			if (item.sets) row->set_sets(*item.sets);
			row->set_subtype(item.subtype);
			row->set_image(item.image);
			if (item.bid) row->set_bid(*item.bid);
			for (auto& component : item.components)
			{
				auto* part = row->add_components();
				part->set_item(component.item);
				part->set_slug(component.slug);
				part->set_name(component.name);
				part->set_image(component.image);
				part->set_required(component.required);
				part->set_owned(component.owned);
			}
		}
	}

	void write(wire::Request& out, ReadParts const& read)
	{
		auto* out_read = out.mutable_read_parts();
		for (auto& label : read.labels) out_read->add_labels(label);
		out_read->set_fetch_prices(read.fetch_prices);
	}

	void write(wire::Request& out, ReadKiosk const&)
	{
		out.mutable_read_kiosk();
	}

	void write(wire::Request& out, ReadMarketItems const& read)
	{
		auto& query = *out.mutable_read_market_items();
		for (auto& id : read.item_ids) query.add_item_ids(id);
	}

	void write(wire::Response& out, MarketItems const& page)
	{
		auto& data = *out.mutable_market_items();
		write_cursor(data.mutable_cursor(), page.cursor);
		for (auto& entry : page.entries)
		{
			auto& row = *data.add_entries();
			row.set_slug(entry.slug);
			write_info(*row.mutable_item(), entry.item);
			row.set_category(static_cast<wire::MarketItems::Entry::Category>(entry.category));
			if (entry.owned) row.set_owned(*entry.owned);
			for (auto count : entry.by_rank) row.add_by_rank(count);
		}
	}

	void write(wire::Request& out, ReadQuote const& read)
	{
		out.mutable_read_quote()->set_slug(read.slug);
		out.mutable_read_quote()->set_component(read.component);
		out.mutable_read_quote()->set_prefetch(read.prefetch);
		out.mutable_read_quote()->set_refresh(read.refresh);
		if (read.summary_ttl) out.mutable_read_quote()->set_summary_ttl(*read.summary_ttl);
		if (read.book) write_variant(*out.mutable_read_quote()->mutable_book(), *read.book);
	}

	void write(wire::Request& out, ReadRelics const& read)
	{
		auto* out_read = out.mutable_read_relics();
		out_read->set_era(read.era);
		out_read->set_fetch_prices(read.fetch_prices);
		out_read->set_planner(read.planner);
		out_read->set_include_unowned(read.include_unowned);
		if (read.planner) out_read->set_squad_size(read.squad_size);
		out_read->set_focus(read.focus);
	}

	std::expected<Request, Response> trading_request(wire::Request& in)
	{
		auto reject = [&](Fault error)
		{
			return std::unexpected(Response{in.id(), std::unexpected(error)});
		};
		if (in.has_read_appraisals())
		{
			auto& read = in.read_appraisals();
			auto mark = cursor(read.arsenal());
			if (!valid_appraisal(mark, read.scope()) ||
				!bounded(read.focus(), read.scope() == wire::UPGRADES ? 1028 : 1024))
				return reject(Fault::invalid);
			return Request{in.id(), ReadAppraisals{mark, static_cast<AppraisalScope>(read.scope()), read.focus()}};
		}
		if (in.has_read_parts())
		{
			auto& msg = in.read_parts();
			if (!msg.labels_size() || msg.labels_size() > 32) return reject(Fault::invalid);
			ReadParts read{{}, msg.fetch_prices()};
			for (auto& label : msg.labels())
			{
				if (label.empty() || label.size() > 256 || label.contains('\0')) return reject(Fault::invalid);
				read.labels.push_back(label);
			}
			return Request{in.id(), std::move(read)};
		}
		if (in.has_read_kiosk()) return Request{in.id(), ReadKiosk{}};
		if (in.has_read_market_items())
		{
			auto& read = in.read_market_items();
			if (!read.item_ids_size() || unsigned(read.item_ids_size()) > ReadMarketItems::limit)
				return reject(Fault::invalid);
			std::set<std::string_view> seen;
			ReadMarketItems query;
			for (auto& id : read.item_ids())
			{
				if (!market_id(id) || !seen.insert(id).second) return reject(Fault::invalid);
				query.item_ids.push_back(id);
			}
			return Request{in.id(), std::move(query)};
		}
		if (in.has_read_quote())
		{
			auto& read = in.read_quote();
			if (read.component().empty())
			{
				if (!valid_slug(read.slug())) return reject(Fault::invalid);
			}
			else if (!read.has_book() || !read.slug().empty() || !read.component().starts_with('/') ||
					 !bounded(read.component(), 1024))
				return reject(Fault::invalid);
			ReadQuote query{read.slug(), read.prefetch()};
			query.component = read.component();
			if (read.has_summary_ttl())
			{
				if (read.summary_ttl() < 60 || read.has_book() || read.prefetch()) return reject(Fault::invalid);
				query.summary_ttl = read.summary_ttl();
			}
			if (read.refresh() && !read.has_book() && !read.has_summary_ttl()) return reject(Fault::invalid);
			query.refresh = read.refresh();
			if (read.has_book())
			{
				query.book = read_variant(read.book());
				if ((query.prefetch && (query.refresh || !query.component.empty())) || !query.book->valid())
					return reject(Fault::invalid);
			}
			return Request{in.id(), std::move(query)};
		}
		if (in.has_read_relics())
		{
			auto const& read = in.read_relics();
			auto const& era = read.era();
			if (era != "lith" && era != "meso" && era != "neo" && era != "axi" && era != "all" && era != "requiem" &&
				!(read.planner() && era == "vanguard"))
				return reject(Fault::invalid);
			if (read.include_unowned() && !read.planner()) return reject(Fault::invalid);
			unsigned squad = read.has_squad_size() ? read.squad_size() : 4;
			if (!squad || squad > 4 || !bounded(read.focus(), 256)) return reject(Fault::invalid);
			bool focused = !read.focus().empty();
			if (read.planner())
			{
				if (read.fetch_prices() != focused) return reject(Fault::invalid);
			}
			else if (focused || read.has_squad_size()) return reject(Fault::invalid);
			return Request{in.id(),
				ReadRelics{era, read.fetch_prices(), read.planner(), read.include_unowned(), squad, read.focus()}};
		}
		return reject(Fault::invalid);
	}

	void write(wire::Response& out, Parts const& parts)
	{
		auto* page = out.mutable_parts();
		page->set_needs_prices(parts.needs_prices);
		if (parts.platinum) page->set_platinum(*parts.platinum);
		if (parts.ducats) page->set_ducats(*parts.ducats);
		if (parts.forma_blueprints) page->set_forma_blueprints(*parts.forma_blueprints);
		for (auto& match : parts.items)
		{
			auto* row = page->add_items();
			row->set_label(match.label);
			row->set_slug(match.slug);
			row->set_name(match.name);
			row->set_set_slug(match.set_slug);
			row->set_vaulted(match.vaulted);
			row->set_ducats(match.ducats);
			if (match.crafted) row->set_crafted(*match.crafted);
			if (match.part) write_sale(row->mutable_part(), *match.part);
			if (match.set_price) write_sale(row->mutable_set_price(), *match.set_price);
			for (auto& part : match.components)
			{
				auto* item = row->add_components();
				item->set_name(part.name);
				item->set_slug(part.slug);
				item->set_image(part.image);
				item->set_required(part.required);
				item->set_owned(part.owned);
			}
		}
	}

	void write(wire::Response& out, Sale const& sale)
	{
		write_sale(out.mutable_sale(), sale);
	}

	void write(wire::Response& out, KioskInventory const& page)
	{
		auto* data = out.mutable_kiosk_inventory();
		for (auto& item : page.items)
		{
			auto* row = data->add_items();
			row->set_name(item.name);
			row->set_slug(item.slug);
			row->set_ducats(item.ducats);
			if (item.parent)
			{
				auto* badges = row->mutable_parent();
				badges->set_owned(item.parent->owned);
				badges->set_mastered(item.parent->mastered);
				badges->set_subsumed(item.parent->subsumed);
			}
			if (item.quote) write_sale(row->mutable_quote(), *item.quote);
		}
	}

	void write(wire::Response& out, RelicSelection const& page)
	{
		auto* data = out.mutable_relic_selection();
		data->set_traces(page.traces);
		data->set_planner(page.planner);
		data->set_observed(page.observed);
		data->set_needs_prices(page.needs_prices);
		for (auto const& row : page.items)
		{
			auto* entry = data->add_items();
			entry->set_name(row.name);
			entry->set_owned(row.owned);
			entry->set_vaulted(row.vaulted);
			if (row.platinum) entry->set_platinum(*row.platinum);
			if (row.ducats) entry->set_ducats(*row.ducats);
			entry->set_item(row.item);
			entry->set_family(row.family);
			entry->set_image(row.image);
			if (row.valid_for_ms) entry->set_valid_for_ms(*row.valid_for_ms);
			if (row.all_parts) entry->set_all_parts(*row.all_parts);
			if (row.all_equipment) entry->set_all_equipment(*row.all_equipment);
			if (row.missing_for_mastery) entry->set_missing_for_mastery(*row.missing_for_mastery);
			for (auto& reward : row.rewards)
			{
				auto* out = entry->add_rewards();
				out->set_name(reward.name);
				out->set_slug(reward.slug);
				out->set_item(reward.item);
				out->set_image(reward.image);
				out->set_rarity(reward.rarity);
				out->set_chance(reward.chance);
				out->set_owned(reward.owned);
				out->set_ducats(reward.ducats);
				if (reward.platinum) out->set_platinum(*reward.platinum);
				out->set_forma(reward.forma);
				out->set_equipment(reward.equipment);
				if (reward.equipment_complete) out->set_equipment_complete(*reward.equipment_complete);
				if (reward.required) out->set_required(*reward.required);
			}
			for (auto& grade : row.refinements)
			{
				auto* out = entry->add_refinements();
				out->set_item(grade.item);
				out->set_grade(grade.grade);
				out->set_owned(grade.owned);
				if (grade.platinum) out->set_platinum(*grade.platinum);
				if (grade.ducats) out->set_ducats(*grade.ducats);
				if (grade.platinum_gain) out->set_platinum_gain(*grade.platinum_gain);
				if (grade.ducat_gain) out->set_ducat_gain(*grade.ducat_gain);
			}
		}
	}

	Result<Response> trading_response(wire::Response& in)
	{
		if (in.has_market_items())
		{
			auto& page = in.market_items();
			MarketItems data{cursor(page.cursor()), {}};
			if (!data.cursor.epoch || !data.cursor.revision || unsigned(page.entries_size()) > ReadMarketItems::limit)
				return fail(Errc::decode, "invalid listing catalog");
			std::set<std::string_view> seen;
			for (auto& row : page.entries())
			{
				auto& entry = data.entries.emplace_back();
				if (!valid_slug(row.slug()) || !market_id(row.item().item_id()) ||
					!seen.insert(row.item().item_id()).second || row.item().name().empty() ||
					!read_info(row.item(), entry.item))
					return fail(Errc::decode, "invalid market item");
				if (unsigned(row.category()) > unsigned(OrderCategory::relics) ||
					(row.by_rank_size() && (!entry.item.limits.rank || row.has_owned() ||
											   unsigned(row.by_rank_size()) != *entry.item.limits.rank + 1)))
					return fail(Errc::decode, "invalid order quantities");
				entry.slug = row.slug();
				entry.category = static_cast<OrderCategory>(row.category());
				if (row.has_owned()) entry.owned = row.owned();
				entry.by_rank.assign(row.by_rank().begin(), row.by_rank().end());
			}
			return Response{in.id(), std::move(data)};
		}
		if (in.has_appraisals())
		{
			auto& page = in.appraisals();
			auto mark = cursor(page.arsenal());
			if (!valid_appraisal(mark, page.scope()) || page.items_size() > 65536)
				return fail(Errc::decode, "invalid appraisal scope");
			Appraisals data{mark, static_cast<AppraisalScope>(page.scope()), {}};
			std::set<std::string_view> seen;
			for (auto& row : page.items())
			{
				if (row.item().empty() || !bounded(row.item(), page.scope() == wire::UPGRADES ? 1028 : 1024) ||
					!bounded(row.image(), 512) || !bounded(row.subtype(), 128) || !seen.emplace(row.item()).second ||
					row.name().size() > 512 || row.ducats() > 10000 ||
					(page.scope() == wire::MASTERY ? !row.slug().empty() : !valid_slug(row.slug())) ||
					(row.has_bid() && (!row.bid() || page.scope() == wire::MASTERY)) ||
					row.has_sets() != (page.scope() == wire::SETS) ||
					(row.has_sets() ? row.components_size() < 2 || row.components_size() > 64 :
									  row.components_size() != 0))
					return fail(Errc::decode, "invalid collection appraisal");
				auto& value = data.items.emplace_back();
				value.item = row.item();
				value.subtype = row.subtype();
				value.image = row.image();
				value.name = row.name();
				value.slug = row.slug();
				value.ducats = row.ducats();
				value.valid_for_ms = row.valid_for_ms();
				if (row.has_platinum()) value.platinum = row.platinum();
				if (row.has_bid()) value.bid = row.bid();
				std::set<std::string_view> parts;
				for (auto& part : row.components())
				{
					if (!part.required() || part.item().empty() || !bounded(part.item(), 1024) ||
						!parts.emplace(part.item()).second || !valid_slug(part.slug()) || part.name().empty() ||
						!bounded(part.name(), 512) || !bounded(part.image(), 512))
						return fail(Errc::decode, "invalid set component");
					value.components.emplace_back(
						part.item(), part.slug(), part.name(), part.image(), part.required(), part.owned());
				}
				if (row.has_sets()) value.sets = row.sets();
				if (row.has_vaulted()) value.vaulted = row.vaulted();
				if (row.has_mastered()) value.mastered = row.mastered();
			}
			return Response{in.id(), std::move(data)};
		}
		if (in.has_parts())
		{
			auto& list = in.parts();
			if (list.items_size() > 32) return fail(Errc::decode, "too many parts");
			Parts value{{}, list.needs_prices()};
			if (list.has_platinum()) value.platinum = list.platinum();
			if (list.has_ducats()) value.ducats = list.ducats();
			if (list.has_forma_blueprints()) value.forma_blueprints = list.forma_blueprints();
			for (auto& row : list.items())
			{
				if (row.label().empty() || row.label().size() > 256 || row.components_size() > 128 ||
					(!row.slug().empty() && !valid_slug(row.slug())) ||
					(!row.set_slug().empty() && !valid_slug(row.set_slug())))
					return fail(Errc::decode, "invalid part");
				auto& item = value.items.emplace_back();
				item.label = row.label();
				item.slug = row.slug();
				item.name = row.name();
				item.set_slug = row.set_slug();
				item.vaulted = row.vaulted();
				item.ducats = row.ducats();
				if (row.has_crafted()) item.crafted = row.crafted();
				if (row.has_part())
				{
					item.part = read_sale(row.part());
					if (!item.part || item.part->slug != item.slug) return fail(Errc::decode, "invalid part price");
				}
				if (row.has_set_price())
				{
					item.set_price = read_sale(row.set_price());
					if (!item.set_price || item.set_price->slug != item.set_slug)
						return fail(Errc::decode, "invalid set price");
				}
				for (auto& part : row.components())
				{
					if (!part.required() || !valid_slug(part.slug())) return fail(Errc::decode, "invalid component");
					item.components.emplace_back(part.slug(), part.name(), part.image(), part.required(), part.owned());
				}
			}
			return Response{in.id(), std::move(value)};
		}
		if (in.has_sale())
		{
			auto sale = read_sale(in.sale());
			if (!sale || (!sale->valid_for_ms && !sale->summary)) return fail(Errc::decode, "invalid sale");
			return Response{in.id(), std::move(*sale)};
		}
		if (in.has_kiosk_inventory())
		{
			auto& list = *in.mutable_kiosk_inventory();
			if (list.items_size() > 8192) return fail(Errc::decode, "too many kiosk entries");
			KioskInventory value;
			for (auto& row : *list.mutable_items())
			{
				if (!row.ducats() || row.ducats() > 10000 || row.name().empty() || row.name().size() > 256 ||
					row.name().contains('\0') || (!row.slug().empty() && !valid_slug(row.slug())))
					return fail(Errc::decode, "invalid kiosk entry");
				auto& item = value.items.emplace_back(
					std::move(*row.mutable_name()), row.ducats(), std::move(*row.mutable_slug()));
				if (row.has_parent())
				{
					auto& p = row.parent();
					item.parent.emplace(p.owned(), p.mastered(), p.subsumed());
				}
				if (row.has_quote())
				{
					item.quote = read_sale(row.quote());
					if (!item.quote || item.quote->slug != item.slug) return fail(Errc::decode, "invalid kiosk quote");
				}
			}
			return Response{in.id(), std::move(value)};
		}
		if (in.has_relic_selection())
		{
			auto& list = *in.mutable_relic_selection();
			if (list.items_size() > (list.planner() ? 2048 : 32)) return fail(Errc::decode, "too many relics");
			RelicSelection value{list.traces(), {}, list.needs_prices(), list.planner(), list.observed()};
			for (auto& row : *list.mutable_items())
			{
				if ((!value.planner && !row.owned()) || row.name().empty() || !bounded(row.name(), 128) ||
					!bounded(row.item(), 256) || !bounded(row.image(), 256) || !bounded(row.family(), 32) ||
					row.rewards_size() > 32 || row.refinements_size() > 8)
					return fail(Errc::decode, "invalid relic");
				auto& item = value.items.emplace_back(std::move(*row.mutable_name()), row.owned(), row.vaulted());
				if (row.has_platinum()) item.platinum = row.platinum();
				if (row.has_ducats()) item.ducats = row.ducats();
				item.item = row.item();
				item.family = row.family();
				item.image = row.image();
				if (row.has_valid_for_ms()) item.valid_for_ms = row.valid_for_ms();
				if (row.has_all_parts() || row.has_all_equipment() || row.has_missing_for_mastery())
				{
					if (!value.planner || !value.observed || row.missing_for_mastery() > unsigned(row.rewards_size()))
						return fail(Errc::decode, "invalid planner progress");
					if (row.has_all_parts()) item.all_parts = row.all_parts();
					if (row.has_all_equipment()) item.all_equipment = row.all_equipment();
					if (row.has_missing_for_mastery()) item.missing_for_mastery = row.missing_for_mastery();
				}
				for (auto& r : row.rewards())
				{
					if (r.name().empty() || !bounded(r.name(), 256) || !bounded(r.item(), 256) ||
						!bounded(r.image(), 512) || !bounded(r.rarity(), 64) ||
						(!r.slug().empty() && !valid_slug(r.slug())) || !(r.chance() > 0 && r.chance() <= 100))
						return fail(Errc::decode, "invalid reward");
					auto& reward = item.rewards.emplace_back(r.name(), r.slug(), r.item(), r.image(), r.rarity(),
						r.chance(), r.owned(), r.ducats(), std::nullopt, r.forma());
					if (r.has_platinum()) reward.platinum = r.platinum();
					if (!bounded(r.equipment(), 256) || (r.has_required() && !r.required()) ||
						(r.has_equipment_complete() && (!value.observed || r.equipment().empty())))
						return fail(Errc::decode, "invalid reward progress");
					reward.equipment = r.equipment();
					if (r.has_equipment_complete()) reward.equipment_complete = r.equipment_complete();
					if (r.has_required()) reward.required = r.required();
				}
				for (auto& g : row.refinements())
				{
					if (g.item().empty() || !bounded(g.item(), 256) || !bounded(g.grade(), 32))
						return fail(Errc::decode, "invalid refinement");
					auto& grade = item.refinements.emplace_back(g.item(), g.grade(), g.owned());
					if (g.has_ducats()) grade.ducats = g.ducats();
					if (g.has_platinum()) grade.platinum = g.platinum();
					if (!std::isfinite(g.platinum_gain()) || !std::isfinite(g.ducat_gain()) ||
						(g.has_platinum_gain() && !grade.platinum) || (g.has_ducat_gain() && !grade.ducats))
						return fail(Errc::decode, "invalid refinement gain");
					if (g.has_platinum_gain()) grade.platinum_gain = g.platinum_gain();
					if (g.has_ducat_gain()) grade.ducat_gain = g.ducat_gain();
				}
			}
			return Response{in.id(), std::move(value)};
		}
		return fail(Errc::decode, "invalid trading response");
	}
} // namespace retinue::service
