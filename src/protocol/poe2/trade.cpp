module;
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <google/protobuf/json/json.h>
#include <service.pb.h>

module retinue.operations;
import :codec_p;

namespace retinue::service
{
	namespace
	{
		void pack(wire::TradeBounds* out, trade::Bounds const& in)
		{
			if (in.min) out->set_min(*in.min);
			if (in.max) out->set_max(*in.max);
		}
		trade::Bounds unpack(wire::TradeBounds const& in)
		{
			trade::Bounds out;
			if (in.has_min()) out.min = in.min();
			if (in.has_max()) out.max = in.max();
			return out;
		}

		void pack(wire::TradeFilter* out, trade::Filter const& in)
		{
			out->set_id(in.id);
			pack(out->mutable_bounds(), in.bounds);
			out->set_option(in.option);
			out->set_disabled(in.disabled);
		}
		trade::Filter unpack(wire::TradeFilter const& in)
		{
			trade::Filter out;
			out.id = in.id();
			out.bounds = unpack(in.bounds());
			out.option = in.option();
			out.disabled = in.disabled();
			return out;
		}

		void pack(wire::TradeGroup* out, trade::Group const& in)
		{
			out->set_mode(in.mode);
			for (auto const& value : in.filters) pack(out->add_filters(), value);
			pack(out->mutable_count(), in.count);
		}
		trade::Group unpack(wire::TradeGroup const& in)
		{
			trade::Group out;
			out.mode = in.mode();
			out.filters.reserve(in.filters_size());
			for (auto const& value : in.filters()) out.filters.push_back(unpack(value));
			out.count = unpack(in.count());
			return out;
		}

		void pack(wire::TradeDraft* out, trade::Draft const& in)
		{
			out->set_league(in.league);
			out->set_base(in.base);
			out->set_name(in.name);
			out->set_rarity(in.rarity);
			out->set_status(in.status);
			out->set_currency(in.currency);
			out->set_indexed(in.indexed);
			out->set_sort(in.sort);
			out->set_descending(in.descending);
			out->set_ungrouped(in.ungrouped);
			pack(out->mutable_price(), in.price);
			pack(out->mutable_level(), in.level);
			for (auto const& value : in.groups) pack(out->add_groups(), value);
			for (auto const& value : in.have) out->add_have(value);
			for (auto const& value : in.want) out->add_want(value);
			pack(out->mutable_stock(), in.stock);
			out->set_copied_item(in.copied_item);
			out->set_omit_base(in.omit_base);
			for (auto const& value : in.conditions) out->add_conditions(value);
		}
		trade::Draft unpack(wire::TradeDraft const& in)
		{
			trade::Draft out;
			out.league = in.league();
			out.base = in.base();
			out.name = in.name();
			out.rarity = in.rarity();
			out.status = in.status();
			out.currency = in.currency();
			out.indexed = in.indexed();
			out.sort = in.sort();
			out.descending = in.descending();
			out.ungrouped = in.ungrouped();
			out.price = unpack(in.price());
			out.level = unpack(in.level());
			out.groups.reserve(in.groups_size());
			for (auto const& value : in.groups()) out.groups.push_back(unpack(value));
			out.have.reserve(in.have_size());
			for (auto const& value : in.have()) out.have.push_back(value);
			out.want.reserve(in.want_size());
			for (auto const& value : in.want()) out.want.push_back(value);
			out.stock = unpack(in.stock());
			out.copied_item = in.copied_item();
			out.omit_base = in.omit_base();
			out.conditions.reserve(in.conditions_size());
			for (auto const& value : in.conditions()) out.conditions.push_back(value);
			return out;
		}

		void pack(wire::TradeCollection* out, trade::Collection const& in)
		{
			for (auto& row : in)
			{
				auto* entry = out->add_entries();
				entry->set_name(row.name);
				entry->set_color(row.color);
				if (row.parent) entry->set_parent(*row.parent);
				if (row.draft) pack(entry->mutable_draft(), *row.draft);
			}
		}
		trade::Collection unpack(wire::TradeCollection const& in)
		{
			trade::Collection out;
			out.reserve(in.entries_size());
			for (auto& entry : in.entries())
			{
				auto& row = out.emplace_back();
				row.name = entry.name();
				row.color = entry.color();
				if (entry.has_parent()) row.parent = entry.parent();
				if (entry.has_draft()) row.draft = unpack(entry.draft());
			}
			return out;
		}

		void pack(wire::TradeRequest::Inspect* out, trade::Inspect const& in)
		{
			out->set_text(in.text);
			out->set_evaluate(in.evaluate);
			out->set_cached_only(in.cached_only);
			out->set_wait_for_details(in.wait_for_details);
			for (auto& recipe : in.recipes)
			{
				auto* row = out->add_recipes();
				row->set_id(recipe.id);
				row->set_lower(recipe.lower);
				row->set_upper(recipe.upper);
				for (auto& section : recipe.sections) row->add_sections(section);
			}
			out->set_league(in.league);
		}
		trade::Inspect unpack(wire::TradeRequest::Inspect const& in)
		{
			trade::Inspect out;
			out.text = in.text();
			out.evaluate = in.evaluate();
			out.cached_only = in.cached_only();
			out.wait_for_details = in.wait_for_details();
			for (auto& recipe : in.recipes())
			{
				auto& row = out.recipes.emplace_back();
				row.id = recipe.id();
				row.lower = recipe.lower();
				row.upper = recipe.upper();
				row.sections.assign(recipe.sections().begin(), recipe.sections().end());
			}
			out.league = in.league();
			return out;
		}

		void pack(wire::TradeRequest::Catalog* out, trade::Catalog const& in)
		{
			out->set_section(in.section);
			out->set_contains(in.contains);
			out->set_offset(in.offset);
			out->set_limit(in.limit);
			for (auto& id : in.ids) out->add_ids(id);
			out->set_league(in.league);
		}
		trade::Catalog unpack(wire::TradeRequest::Catalog const& in)
		{
			trade::Catalog out;
			out.section = in.section();
			out.contains = in.contains();
			out.offset = in.offset();
			out.limit = in.limit();
			out.ids.assign(in.ids().begin(), in.ids().end());
			out.league = in.league();
			return out;
		}

		void pack(wire::TradeRequest::Search* out, trade::Search const& in)
		{
			pack(out->mutable_draft(), in.draft);
			out->set_refresh(in.refresh);
			out->set_automatic(in.automatic);
		}
		trade::Search unpack(wire::TradeRequest::Search const& in)
		{
			trade::Search out;
			out.draft = unpack(in.draft());
			out.refresh = in.refresh();
			out.automatic = in.automatic();
			return out;
		}

		void pack(wire::TradeRequest::Page* out, trade::Page const& in)
		{
			out->set_handle(in.handle);
			out->set_offset(in.offset);
		}
		trade::Page unpack(wire::TradeRequest::Page const& in)
		{
			trade::Page out;
			out.handle = in.handle();
			out.offset = in.offset();
			return out;
		}

		void pack(wire::TradeRequest::Prices* out, trade::Prices const& in)
		{
			out->set_league(in.league);
			out->set_quote(in.quote);
			out->set_rates(in.rates);
			for (auto const& value : in.instruments) out->add_instruments(value);
		}
		trade::Prices unpack(wire::TradeRequest::Prices const& in)
		{
			trade::Prices out;
			out.league = in.league();
			out.quote = in.quote();
			out.rates = in.rates();
			out.instruments.reserve(in.instruments_size());
			for (auto const& value : in.instruments()) out.instruments.push_back(value);
			return out;
		}

		void pack(wire::TradeRequest::Estimate* out, trade::Estimate const& in)
		{
			out->set_league(in.league);
			out->set_text(in.text);
			out->set_details(in.details);
		}
		trade::Estimate unpack(wire::TradeRequest::Estimate const& in)
		{
			trade::Estimate out;
			out.league = in.league();
			out.text = in.text();
			out.details = in.details();
			return out;
		}

		void pack(wire::TradeChoice::Option* out, trade::Option const& in)
		{
			out->set_id(in.id);
			out->set_label(in.label);
		}
		trade::Option unpack(wire::TradeChoice::Option const& in)
		{
			trade::Option out;
			out.id = in.id();
			out.label = in.label();
			return out;
		}

		void pack(wire::TradeChoice* out, trade::Choice const& in)
		{
			out->set_id(in.id);
			out->set_label(in.label);
			out->set_group(in.group);
			out->set_icon(in.icon);
			out->set_numeric(in.numeric);
			for (auto const& value : in.options) pack(out->add_options(), value);
		}
		trade::Choice unpack(wire::TradeChoice const& in)
		{
			trade::Choice out;
			out.id = in.id();
			out.label = in.label();
			out.group = in.group();
			out.icon = in.icon();
			out.numeric = in.numeric();
			out.options.reserve(in.options_size());
			for (auto const& value : in.options()) out.options.push_back(unpack(value));
			return out;
		}

		void pack(wire::TradeModifier::Roll* out, trade::Roll const& in)
		{
			out->set_value(in.value);
			out->set_min(in.min);
			out->set_max(in.max);
		}
		trade::Roll unpack(wire::TradeModifier::Roll const& in)
		{
			trade::Roll out;
			out.value = in.value();
			out.min = in.min();
			out.max = in.max();
			return out;
		}

		void pack(wire::TradeModifier* out, trade::Modifier const& in)
		{
			out->set_text(in.text);
			out->set_section(in.section);
			out->set_id(in.id);
			out->set_resolution(in.resolution);
			if (in.value) out->set_value(*in.value);
			for (auto const& value : in.rolls) pack(out->add_rolls(), value);
			out->set_affix(in.affix);
			out->set_name(in.name);
			out->set_tier(in.tier);
			for (auto const& value : in.tags) out->add_tags(value);
			out->set_group(in.group);
			out->set_selected(in.selected);
			pack(out->mutable_fuzzy(), in.fuzzy);
			pack(out->mutable_all_mods(), in.all_mods);
			for (auto& preset : in.presets)
			{
				auto* row = out->add_presets();
				row->set_id(preset.id);
				row->set_enabled(preset.enabled);
				pack(row->mutable_bounds(), preset.bounds);
			}
			out->set_tiers(in.tiers);
			out->set_best_tier(in.best_tier);
			out->set_warning(in.warning);
			if (in.warning_roll) out->set_warning_roll(*in.warning_roll);
			if (in.score) out->set_score(*in.score);
			out->set_exact(in.exact);
			out->set_baseline(in.baseline);
			for (auto& value : in.merged_into) out->add_merged_into(value);
			out->set_explicit_id(in.explicit_id);
			out->set_broad_rank(in.broad_rank);
			for (auto const& value : in.sources) out->add_sources(value);
		}
		trade::Modifier unpack(wire::TradeModifier const& in)
		{
			trade::Modifier out;
			out.text = in.text();
			out.section = in.section();
			out.id = in.id();
			out.resolution = in.resolution();
			if (in.has_value()) out.value = in.value();
			out.rolls.reserve(in.rolls_size());
			for (auto const& value : in.rolls()) out.rolls.push_back(unpack(value));
			out.affix = in.affix();
			out.name = in.name();
			out.tier = in.tier();
			out.tags.reserve(in.tags_size());
			for (auto const& value : in.tags()) out.tags.push_back(value);
			out.group = in.group();
			out.selected = in.selected();
			out.fuzzy = unpack(in.fuzzy());
			out.all_mods = unpack(in.all_mods());
			for (auto& row : in.presets()) out.presets.push_back({row.id(), row.enabled(), unpack(row.bounds())});
			out.tiers = in.tiers();
			out.best_tier = in.best_tier();
			out.warning = in.warning();
			if (in.has_warning_roll()) out.warning_roll = in.warning_roll();
			if (in.has_score()) out.score = in.score();
			out.exact = in.exact();
			out.baseline = in.baseline();
			for (auto& value : in.merged_into()) out.merged_into.push_back(value);
			out.explicit_id = in.explicit_id();
			out.broad_rank = in.broad_rank();
			out.sources.reserve(in.sources_size());
			for (auto const& value : in.sources()) out.sources.push_back(value);
			return out;
		}

		void pack(wire::TradeItem* out, trade::Item const& in)
		{
			out->set_base(in.base);
			out->set_name(in.name);
			out->set_rarity(in.rarity);
			out->set_item_class(in.item_class);
			out->set_level(in.level);
			auto property = [](wire::TradeItem::Property* prop, trade::Property const& value)
			{
				prop->set_text(value.text);
				if (value.modifier) prop->set_modifier(*value.modifier);
				for (auto span : value.values)
				{
					auto* part = prop->add_values();
					part->set_start(span.start);
					part->set_end(span.end);
					part->set_kind(span.kind);
				}
			};
			for (auto& value : in.requirements) property(out->add_requirements(), value);
			for (auto& value : in.properties) property(out->add_properties(), value);
			for (auto const& value : in.conditions) out->add_conditions(value);
			for (auto const& value : in.modifiers) pack(out->add_modifiers(), value);
			out->set_wiki(in.wiki);
			out->set_instrument(in.instrument);
			for (auto const& value : in.variants) out->add_variants(value);
			out->set_category(in.category);
			out->set_unavailable(in.unavailable);
			out->set_ranking(in.ranking);
			out->set_profile(in.profile);
			out->set_base_required(in.base_required);
			out->set_automatic(in.automatic);
			out->set_prediction_available(in.prediction_available);
			out->set_offer_exact(in.offer_exact);
		}
		trade::Item unpack(wire::TradeItem const& in)
		{
			trade::Item out;
			out.base = in.base();
			out.name = in.name();
			out.rarity = in.rarity();
			out.item_class = in.item_class();
			out.level = in.level();
			auto property = [&](wire::TradeItem::Property const& value)
			{
				trade::Property prop{value.text()};
				if (value.has_modifier() && value.modifier() < unsigned(in.modifiers_size()))
					prop.modifier = value.modifier();
				unsigned end{};
				for (auto& part : value.values())
				{
					if (part.start() < end || part.start() >= part.end() || part.end() > prop.text.size()) continue;
					prop.values.emplace_back(part.start(), part.end(), part.kind());
					end = part.end();
				}
				return prop;
			};
			out.requirements.reserve(in.requirements_size());
			for (auto& value : in.requirements()) out.requirements.push_back(property(value));
			out.properties.reserve(in.properties_size());
			for (auto& value : in.properties()) out.properties.push_back(property(value));
			out.conditions.reserve(in.conditions_size());
			for (auto const& value : in.conditions()) out.conditions.push_back(value);
			out.modifiers.reserve(in.modifiers_size());
			for (auto const& value : in.modifiers()) out.modifiers.push_back(unpack(value));
			out.wiki = in.wiki();
			out.instrument = in.instrument();
			out.variants.reserve(in.variants_size());
			for (auto const& value : in.variants()) out.variants.push_back(value);
			out.category = in.category();
			out.unavailable = in.unavailable();
			out.ranking = in.ranking();
			out.profile = in.profile();
			out.base_required = in.base_required();
			out.automatic = in.automatic();
			out.prediction_available = in.prediction_available();
			out.offer_exact = in.offer_exact();
			return out;
		}

		void pack(wire::TradeListing* out, trade::Listing const& in)
		{
			out->set_id(in.id);
			out->set_account(in.account);
			out->set_online(in.online);
			out->set_indexed_ms(in.indexed_ms);
			out->set_method(in.method);
			if (in.required_level) out->set_required_level(*in.required_level);
			if (in.gem_level) out->set_gem_level(*in.gem_level);
			if (in.sockets) out->set_sockets(*in.sockets);
			out->set_quality(in.quality);
			if (in.dps) out->set_dps(*in.dps);
			out->set_amount(in.amount);
			out->set_currency(in.currency);
			if (in.offers.empty()) pack(out->mutable_item(), in.item);
			for (auto& offer : in.offers)
			{
				auto* row = out->add_offers();
				row->set_pay(offer.pay);
				row->set_amount(offer.amount);
				row->set_receive(offer.receive);
				row->set_lot(offer.lot);
				row->set_stock(offer.stock);
				row->set_pay_text(offer.pay_text);
				row->set_receive_text(offer.receive_text);
			}
			out->set_icon(in.icon);
			out->set_whisper(in.whisper);
			for (auto const& value : in.stat_ids) out->add_stat_ids(value);
		}
		trade::Listing unpack(wire::TradeListing const& in)
		{
			trade::Listing out;
			out.id = in.id();
			out.account = in.account();
			out.online = in.online();
			out.indexed_ms = in.indexed_ms();
			out.method = in.method();
			if (in.has_required_level()) out.required_level = in.required_level();
			if (in.has_gem_level()) out.gem_level = in.gem_level();
			if (in.has_sockets()) out.sockets = in.sockets();
			out.quality = in.quality();
			if (in.has_dps()) out.dps = in.dps();
			out.amount = in.amount();
			out.currency = in.currency();
			if (in.has_item()) out.item = unpack(in.item());
			out.offers.reserve(in.offers_size());
			for (auto& offer : in.offers())
				out.offers.emplace_back(offer.pay(), offer.amount(), offer.receive(), offer.lot(), offer.stock(),
					offer.pay_text(), offer.receive_text());
			out.icon = in.icon();
			out.whisper = in.whisper();
			out.stat_ids.reserve(in.stat_ids_size());
			for (auto const& value : in.stat_ids()) out.stat_ids.push_back(value);
			return out;
		}

		void pack(wire::TradePrice* out, trade::Price const& in)
		{
			out->set_id(in.id);
			out->set_currency(in.currency);
			out->set_value(in.value);
			for (auto const& value : in.history) out->add_history(value);
			for (auto const& value : in.timestamps) out->add_timestamps(value);
			if (in.low) out->set_low(*in.low);
			if (in.high) out->set_high(*in.high);
			if (in.confidence) out->set_confidence(*in.confidence);
			for (auto const& id : in.suggested) out->add_suggested(id);
			for (auto const& id : in.lowering) out->add_lowering(id);
		}
		trade::Price unpack(wire::TradePrice const& in)
		{
			trade::Price out;
			out.id = in.id();
			out.currency = in.currency();
			out.value = in.value();
			out.history.reserve(in.history_size());
			for (auto const& value : in.history()) out.history.push_back(value);
			out.timestamps.reserve(in.timestamps_size());
			for (auto const& value : in.timestamps()) out.timestamps.push_back(value);
			if (in.has_low()) out.low = in.low();
			if (in.has_high()) out.high = in.high();
			if (in.has_confidence()) out.confidence = in.confidence();
			out.suggested.assign(in.suggested().begin(), in.suggested().end());
			out.lowering.assign(in.lowering().begin(), in.lowering().end());
			return out;
		}

		void pack(wire::TradeReply::Window* out, trade::Window const& in)
		{
			out->set_usage(in.usage);
			out->set_expires_ms(in.expires_ms);
		}
		trade::Window unpack(wire::TradeReply::Window const& in)
		{
			trade::Window out;
			out.usage = in.usage();
			out.expires_ms = in.expires_ms();
			return out;
		}

		void pack(wire::TradeReply* out, trade::Reply const& in)
		{
			out->set_revision(in.revision);
			out->set_league(in.league);
			out->set_status(in.status);
			out->set_retry_ms(in.retry_ms);
			out->set_budget_observed_ns(in.budget_observed_ns);
			for (auto const& value : in.windows) pack(out->add_windows(), value);
			for (auto const& value : in.choices) pack(out->add_choices(), value);
			if (in.item) pack(out->mutable_item(), *in.item);
			out->set_handle(in.handle);
			out->set_search_id(in.search_id);
			out->set_url(in.url);
			out->set_total(in.total);
			if (in.next) out->set_next(*in.next);
			for (auto const& value : in.listings) pack(out->add_listings(), value);
			if (in.draft) pack(out->mutable_draft(), *in.draft);
			for (auto const& value : in.prices) pack(out->add_prices(), value);
			out->set_stale(in.stale);
			out->set_share_code(in.share_code);
			if (!in.preview.empty()) pack(out->mutable_preview(), in.preview);
			for (auto& rate : in.rates)
			{
				auto* row = out->add_rates();
				row->set_id(rate.id);
				row->set_factor(rate.factor);
			}
		}
		trade::Reply unpack(wire::TradeReply const& in)
		{
			trade::Reply out;
			out.revision = in.revision();
			out.league = in.league();
			out.status = in.status();
			out.retry_ms = in.retry_ms();
			out.budget_observed_ns = in.budget_observed_ns();
			out.windows.reserve(in.windows_size());
			for (auto const& value : in.windows()) out.windows.push_back(unpack(value));
			out.choices.reserve(in.choices_size());
			for (auto const& value : in.choices()) out.choices.push_back(unpack(value));
			if (in.has_item()) out.item = unpack(in.item());
			out.handle = in.handle();
			out.search_id = in.search_id();
			out.url = in.url();
			out.total = in.total();
			if (in.has_next()) out.next = in.next();
			out.listings.reserve(in.listings_size());
			for (auto const& value : in.listings()) out.listings.push_back(unpack(value));
			if (in.has_draft()) out.draft = unpack(in.draft());
			out.prices.reserve(in.prices_size());
			for (auto const& value : in.prices()) out.prices.push_back(unpack(value));
			out.stale = in.stale();
			out.share_code = in.share_code();
			out.preview = unpack(in.preview());
			for (auto& row : in.rates()) out.rates.push_back({row.id(), row.factor()});
			return out;
		}

		bool text(std::string const& s)
		{
			return !s.empty() && bounded(s, 32768);
		}
		bool recipes(wire::TradeRequest::Inspect const& inspect)
		{
			if (!inspect.recipes_size()) return true;
			if (!inspect.evaluate() || inspect.recipes_size() > 8) return false;
			static const std::set<std::string_view> allowed{"explicit", "implicit", "pseudo", "fractured", "desecrated",
				"crafted", "enchant", "augment", "skill", "sanctum"};
			std::set<unsigned> ids;
			for (auto& recipe : inspect.recipes())
			{
				if (!recipe.id() || !ids.insert(recipe.id()).second || recipe.sections_size() > 10 ||
					recipe.lower() < -50 || recipe.upper() > 50 || recipe.lower() > recipe.upper() ||
					recipe.lower() == 50 || recipe.upper() == -50)
					return false;
				std::set<std::string_view> used;
				for (auto& section : recipe.sections())
					if (!allowed.contains(section) || !used.insert(section).second) return false;
			}
			return true;
		}
		bool valid(trade::Bounds const& bounds)
		{
			return (!bounds.min || std::abs(*bounds.min) <= 1e9) && (!bounds.max || std::abs(*bounds.max) <= 1e9) &&
			       (!bounds.min || !bounds.max || *bounds.min <= *bounds.max);
		}
		bool valid(trade::Draft const& d)
		{
			if (!bounded(d.copied_item, 32768) || !bounded(d.league, 256) || !bounded(d.base, 256) ||
				!bounded(d.name, 256) || !valid(d.price) || !valid(d.stock) || !valid(d.level) ||
				d.have.size() > trade::exchange_side_limit || d.want.size() > trade::exchange_side_limit ||
				d.have.empty() != d.want.empty() || d.groups.size() > 32 || d.conditions.size() > 12)
				return false;
			unsigned n{};
			for (auto& g : d.groups)
			{
				if (g.filters.empty() || !valid(g.count)) return false;
				for (auto& f : g.filters)
					if (++n > 160 || f.id.empty() || !bounded(f.id, 512) || !bounded(f.option, 256) || !valid(f.bounds))
						return false;
			}
			return true;
		}
	} // namespace

	Result<trade::Draft> search_document(std::string_view bytes)
	{
		wire::TradeDraft message;
		if (bytes.empty() || bytes.size() > trade::share_limit ||
			!google::protobuf::json::JsonStringToMessage(bytes, &message).ok())
			return fail(Errc::invalid, "invalid saved trade search");
		auto draft = unpack(message);
		if (!valid(draft)) return fail(Errc::invalid, "invalid saved search fields");
		return draft;
	}

	Result<std::string> search_document(trade::Draft const& draft)
	{
		if (!valid(draft)) return fail(Errc::invalid, "invalid search fields");
		wire::TradeDraft message;
		pack(&message, draft);
		std::string bytes;
		if (!google::protobuf::json::MessageToJsonString(message, &bytes).ok() || bytes.size() > trade::share_limit)
			return fail(Errc::invalid, "encode saved search");
		return bytes;
	}

	void write(wire::Request& out, trade::Request const& data)
	{
		auto* dst = out.mutable_trade();
		dst->set_revision(data.revision);
		std::visit(
			[dst]<class T>(T const& op)
			{
				if constexpr (std::is_same_v<T, trade::Inspect>) pack(dst->mutable_inspect(), op);
				else if constexpr (std::is_same_v<T, trade::Catalog>) pack(dst->mutable_catalog(), op);
				else if constexpr (std::is_same_v<T, trade::Search>) pack(dst->mutable_search(), op);
				else if constexpr (std::is_same_v<T, trade::Restore>) pack(dst->mutable_restore(), op.draft);
				else if constexpr (std::is_same_v<T, trade::Page>) pack(dst->mutable_page(), op);
				else if constexpr (std::is_same_v<T, trade::Prices>) pack(dst->mutable_prices(), op);
				else if constexpr (std::is_same_v<T, trade::Estimate>) pack(dst->mutable_estimate(), op);
				else if constexpr (std::is_same_v<T, trade::Import>) dst->set_import_code(op.code);
				else if constexpr (std::is_same_v<T, trade::Export>) pack(dst->mutable_export_tree(), op.tree);
				else if (auto* url = std::get_if<std::string>(&op.direction)) dst->mutable_link()->set_url(*url);
				else pack(dst->mutable_link()->mutable_draft(), std::get<trade::Draft>(op.direction));
			},
			data.operation);
	}

	std::expected<Request, Response> trade_request(wire::Request& in)
	{
		auto reject = std::unexpected(Response{in.id(), std::unexpected(Fault::invalid)});
		auto& q = in.trade();
		trade::Request op;
		op.revision = q.revision();
		switch (q.operation_case())
		{
		case wire::TradeRequest::kImportCode:
			if (!bounded(q.import_code(), trade::share_limit) || q.import_code().empty()) return reject;
			op.operation = trade::Import{q.import_code()};
			break;
		case wire::TradeRequest::kExportTree:
		{
			if (!q.export_tree().entries_size() || q.export_tree().entries_size() > 256) return reject;
			auto tree = unpack(q.export_tree());
			for (auto& row : tree)
				if (!bounded(row.name, 256) || !bounded(row.color, 32) || (row.draft && !valid(*row.draft)))
					return reject;
			op.operation = trade::Export{std::move(tree)};
			break;
		}
		case wire::TradeRequest::kInspect:
			if (!text(q.inspect().text()) || !bounded(q.inspect().league(), 256) || !recipes(q.inspect()))
				return reject;
			op.operation = unpack(q.inspect());
			break;
		case wire::TradeRequest::kCatalog:
			if (!bounded(q.catalog().contains(), 256) || q.catalog().limit() > 256 ||
				!bounded(q.catalog().league(), 256))
				return reject;
			if (q.catalog().section() == "item_bases" && !q.catalog().ids_size()) return reject;
			if (q.catalog().ids_size())
			{
				auto& catalog = q.catalog();
				auto limit = catalog.section() == "stats"      ? 160 :
				             catalog.section() == "item_bases" ? 64 :
				             catalog.section() == "currencies" ? 2 * trade::exchange_side_limit :
				                                                 0;
				if (catalog.ids_size() > limit || catalog.offset() || catalog.limit() || !catalog.contains().empty())
					return reject;
				for (auto& id : catalog.ids())
					if (id.empty() || !bounded(id, 512)) return reject;
			}
			op.operation = unpack(q.catalog());
			break;
		case wire::TradeRequest::kSearch:
		{
			auto search = unpack(q.search());
			if (!valid(search.draft)) return reject;
			op.operation = std::move(search);
			break;
		}
		case wire::TradeRequest::kRestore:
		{
			auto draft = unpack(q.restore());
			if (draft.copied_item.empty() || !valid(draft)) return reject;
			op.operation = trade::Restore{std::move(draft)};
			break;
		}
		case wire::TradeRequest::kPage:
			if (!q.page().handle() || q.page().offset() >= 1000) return reject;
			op.operation = unpack(q.page());
			break;
		case wire::TradeRequest::kLink:
			if (q.link().has_url() && text(q.link().url())) op.operation = trade::Link{q.link().url()};
			else if (q.link().has_draft())
			{
				auto d = unpack(q.link().draft());
				if (!valid(d) || !d.copied_item.empty()) return reject;
				op.operation = trade::Link{std::move(d)};
			}
			else return reject;
			break;
		case wire::TradeRequest::kPrices:
		{
			if (!bounded(q.prices().league(), 256) || q.prices().instruments_size() > 128 ||
				!bounded(q.prices().quote(), 128) || !q.prices().instruments_size() ||
				(q.prices().rates() && q.prices().quote().empty()))
				return reject;
			std::set<std::string_view> ids;
			for (auto& instrument : q.prices().instruments())
				if (instrument.empty() || !bounded(instrument, 128) || !ids.insert(instrument).second) return reject;
			op.operation = unpack(q.prices());
			break;
		}
		case wire::TradeRequest::kEstimate:
			if (!text(q.estimate().text()) || !bounded(q.estimate().league(), 256)) return reject;
			op.operation = unpack(q.estimate());
			break;
		default: return reject;
		}
		return Request{in.id(), std::move(op)};
	}

	void write(wire::Response& out, trade::Reply const& reply)
	{
		pack(out.mutable_trade(), reply);
	}

	Result<Response> trade_response(wire::Response& in)
	{
		auto& r = in.trade();
		if (r.windows_size() > 64 || r.choices_size() > 2048 || r.listings_size() > trade::listing_limit ||
			r.prices_size() > 128 || !bounded(r.status(), 128) || !bounded(r.league(), 256) ||
			!bounded(r.search_id(), trade::url_limit) || !bounded(r.url(), trade::url_limit) ||
			r.preview().entries_size() > 256 || !bounded(r.share_code(), trade::share_limit) || r.rates_size() > 128)
			return fail(Errc::decode, "trade reply");
		unsigned count{};
		for (auto& row : r.listings())
			for (auto& offer : row.offers())
			{
				if (++count > trade::exchange_offer_limit || offer.pay().empty() || offer.receive().empty() ||
					!bounded(offer.pay(), 128) || !bounded(offer.receive(), 128) || offer.pay() == offer.receive() ||
					!(offer.amount() > 0 && offer.amount() <= 1e12 && offer.lot() >= 1 &&
						offer.lot() <= offer.stock()) ||
					!bounded(offer.pay_text(), 512) || !bounded(offer.receive_text(), 512))
					return fail(Errc::decode, "exchange offer");
			}
		for (auto& price : r.prices())
		{
			if (price.suggested_size() > 6 || price.lowering_size() > 3 ||
				(price.has_confidence() && !(price.confidence() >= 0 && price.confidence() <= 100)))
				return fail(Errc::decode, "estimate details");
			for (auto ids : {&price.suggested(), &price.lowering()})
				for (auto& id : *ids)
					if (id.empty() || !bounded(id, 512)) return fail(Errc::decode, "estimate filter");
		}
		for (auto& rate : r.rates())
			if (!bounded(rate.id(), 128) || !std::isfinite(rate.factor()) || rate.factor() <= 0)
				return fail(Errc::decode, "trade rate");
		constexpr std::uint64_t day_ms = 86'400'000;
		if (r.retry_ms() > day_ms || (!r.budget_observed_ns() && (r.retry_ms() || r.windows_size())))
			return fail(Errc::decode, "trade budget");
		for (auto& w : r.windows())
			if (!(w.usage() >= 0 && w.usage() <= 1) || w.expires_ms() > day_ms)
				return fail(Errc::decode, "trade window");
		auto out = unpack(r);
		if (out.draft && !valid(*out.draft)) return fail(Errc::decode, "trade draft");
		for (auto& row : out.preview)
			if (row.draft && !valid(*row.draft)) return fail(Errc::decode, "shared draft");
		return Response{in.id(), std::move(out)};
	}
} // namespace retinue::service
