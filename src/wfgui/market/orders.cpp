module;
#include <algorithm>
#include <charconv>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

module retinue.wfgui.app;
import retinue.protocol.mutation;

namespace retinue::wfgui
{
	bool Workbench::update(service::MarketRequest edit)
	{
		auto result = desktop.account(std::move(edit));
		if (!result) banner.set(std::string(result.error().operation));
		else
		{
			banner.set("");
			password.set("");
		}
		return bool(result);
	}
	std::string order_detail(service::MarketOrder const& row)
	{
		std::string text;
		auto add = [&](std::string part)
		{
			if (!text.empty()) text += " / ";
			text += part;
		};
		if (row.rank) add("Rank " + std::to_string(*row.rank));
		if (row.charges) add(std::to_string(*row.charges) + " charges");
		if (!row.subtype.empty()) add(row.subtype);
		if (row.amber_stars) add(std::to_string(*row.amber_stars) + " amber");
		if (row.cyan_stars) add(std::to_string(*row.cyan_stars) + " cyan");
		if (auto lot = row.per_trade.value_or(1); lot > 1) add(std::to_string(lot) + " per trade");
		return text;
	}

	ItemTarget order_target(service::MarketOrder const& row, OrderItems const* items)
	{
		ItemTarget target{
			row.item, row.item, {}, {}, {row.rank, row.charges, row.amber_stars, row.cyan_stars, row.subtype}};
		if (items)
		{
			if (auto it = items->find(row.item); it != items->end())
			{
				target.name = it->second.item.name;
				if (target.variant.valid()) target.slug = it->second.slug;
			}
		}
		return target;
	}

	bool can_list(service::ListingInfo const& book, service::MarketVariant const& v)
	{
		auto exact = [](std::optional<unsigned> value, std::optional<unsigned> limit)
		{
			return limit ? value && *value <= *limit : !value;
		};
		auto& limits = book.limits;
		return service::market_id(book.item_id) && v.valid() && exact(v.rank, limits.rank) &&
		       exact(v.charges, limits.charges) && exact(v.amber_stars, limits.amber_stars) &&
		       exact(v.cyan_stars, limits.cyan_stars) &&
		       (book.subtypes.empty() ? v.subtype.empty() : std::ranges::contains(book.subtypes, v.subtype));
	}

	void PostForm::reset(unsigned lot)
	{
		issue.set("");
		price_edited = quantity_edited = false;
		price.set("");
		quantity.set(std::to_string(lot));
	}

	void PostForm::reconcile(DesktopState const& state)
	{
		if (!submitted) return;
		auto& sent = *submitted;
		auto& page = state.account.value;
		auto warn = [&](std::string message)
		{
			issue.set(sent.title + ": " + message);
		};
		if (!page)
		{
			warn("Post interrupted. Check your orders before posting again.");
			return;
		}
		if (page->account != sent.before->account)
		{
			issue.set("");
			submitted.reset();
			return;
		}
		if (state.account_pending) return;
		auto& receipt = state.order;
		if (receipt && receipt->identity == sent.identity && receipt->state == service::EffectState::rejected)
			warn("Order rejected. Check your order details.");
		else if (!state.account_error.empty())
			warn(std::string(state.account_error) + ". Check your orders before posting again.");
		else if (!state.account.error.empty())
		{
			warn("Could not refresh orders. Check your orders before posting again.");
			return;
		}
		else if (state.account.loading) return;
		else
		{
			// A pre-existing identical listing is not evidence of this post.
			auto matches = [&](service::MarketOrder const& row)
			{
				if (row.item != sent.terms.item || row.per_trade.value_or(1) != sent.terms.per_trade.value_or(1))
					return false;
				auto terms = sent.terms;
				terms.id = row.id;
				terms.per_trade = row.per_trade;
				return row == terms && !std::ranges::contains(sent.before->orders, row.id, &service::MarketOrder::id);
			};
			if (!receipt || receipt->identity != sent.identity || receipt->state != service::EffectState::confirmed ||
				!page->unresolved.empty() || !std::ranges::any_of(page->orders, matches))
				warn("Post not verified. Review your orders before posting again.");
			else issue.set("");
		}
		submitted.reset();
	}

	void PostForm::suggest(service::PublicBook const* book, service::OrderSide side, unsigned lot)
	{
		if (!quantity_edited) quantity.set(std::to_string(lot));
		if (price_edited) return;
		if (!book)
		{
			price.set("");
			return;
		}
		auto& offers = side == service::OrderSide::buy ? book->buy : book->sell;
		// Provider prices are per lot, not per unit.
		auto best = std::ranges::find(offers, lot, &service::PublicBook::Offer::per_trade);
		price.set(best == offers.end() ? std::string{} : std::to_string(best->platinum));
	}

	ui::Binding<std::string> PostForm::price_input()
	{
		return price.binding().onChange([this](auto const&) { price_edited = true; });
	}
	ui::Binding<std::string> PostForm::quantity_input()
	{
		return quantity.binding().onChange([this](auto const&) { quantity_edited = true; });
	}

	void OrderDraft::prepare()
	{
		price = std::to_string(order.platinum);
		lot = std::to_string(order.per_trade.value_or(1));
		quantity = intent == Intent::close ? lot : std::to_string(order.quantity);
		auto field = [](std::optional<unsigned> value)
		{
			return value ? std::to_string(*value) : std::string{};
		};
		rank = field(order.rank);
		charges = field(order.charges);
		amber = field(order.amber_stars);
		cyan = field(order.cyan_stars);
		subtype = order.subtype;
		visible = order.visible;
	}

	namespace
	{
		std::optional<unsigned> integer(std::string const& text, unsigned min, unsigned max)
		{
			unsigned value{};
			auto end = text.data() + text.size();
			auto result = std::from_chars(text.data(), end, value);
			if (result.ec != std::errc{} || result.ptr != end || value < min || value > max) return {};
			return value;
		}
	} // namespace

	service::MarketVariant OrderDraft::limits() const
	{
		if (intent != Intent::save) return {};
		auto result = item ? item->limits : service::MarketVariant{};
		if (!order.id.empty())
		{
			// Existing terms are evidence even for an incomplete catalog, including explicit zeroes.
			result.rank = std::max(result.rank, order.rank);
			result.charges = std::max(result.charges, order.charges);
			result.amber_stars = std::max(result.amber_stars, order.amber_stars);
			result.cyan_stars = std::max(result.cyan_stars, order.cyan_stars);
		}
		return result;
	}

	bool OrderDraft::lot_editable() const
	{
		return intent == Intent::save &&
		       ((item && item->bulk_tradable) || (!order.id.empty() && order.per_trade.value_or(1) > 1));
	}

	ui::IntegerSteps OrderDraft::quantity_steps() const
	{
		auto size = order.per_trade.value_or(1);
		if (lot_editable()) size = integer(lot, 1, 6).value_or(size);
		return {size, intent == Intent::close ? order.quantity : 1000000u, size};
	}

	std::expected<service::MarketOrder, std::string> OrderDraft::checked() const
	{
		auto row = order;
		if (intent == Intent::remove) return row;
		auto count = integer(quantity, 1, quantity_steps().maximum);
		if (!count) return std::unexpected("Invalid quantity");
		row.quantity = *count;
		if (intent == Intent::save)
		{
			auto platinum = integer(price, 1, 1000000);
			if (!platinum) return std::unexpected("Invalid platinum amount");
			row.platinum = *platinum;
			if (item && item->item_id != row.item) return std::unexpected("Order item changed");
			auto bounded = [](auto& value, auto limit, std::string const& text)
			{
				if (!value && text.empty()) return true;
				if (!limit) return false;
				auto next = integer(text, 0, *limit);
				if (!next) return false;
				value = *next;
				return true;
			};
			auto bounds = limits();
			if (!bounded(row.rank, bounds.rank, rank)) return std::unexpected("Invalid rank");
			if (!bounded(row.charges, bounds.charges, charges)) return std::unexpected("Invalid charges");
			if (!bounded(row.amber_stars, bounds.amber_stars, amber)) return std::unexpected("Invalid amber stars");
			if (!bounded(row.cyan_stars, bounds.cyan_stars, cyan)) return std::unexpected("Invalid cyan stars");
			if (subtype != order.subtype)
			{
				if (!item || !std::ranges::contains(item->subtypes, subtype)) return std::unexpected("Invalid subtype");
				row.subtype = subtype;
			}
			if (row.id.empty())
			{
				service::MarketVariant variant{row.rank, row.charges, row.amber_stars, row.cyan_stars, row.subtype};
				if (!item || !can_list(*item, variant)) return std::unexpected("Check the item variant");
			}
			auto per = integer(lot, 1, 6);
			if (!per) return std::unexpected("Per trade must be 1 to 6");
			if (*per != 1 && !lot_editable()) return std::unexpected("Invalid lot size");
			if (row.per_trade || *per != 1) row.per_trade = per;

			// A visibility-only edit must not round a provider's partial lot.
			bool visibility_only = !row.id.empty() && visible != order.visible && row == order;
			if (!visibility_only) row.quantity = std::max(*per, row.quantity / *per * *per);
			row.visible = visible;
		}
		else if (auto per = row.per_trade.value_or(1); !per || row.quantity % per)
			return std::unexpected("Enter a multiple of " + std::to_string(per));
		if (!service::valid_order(row)) return std::unexpected("Check price, quantity and item variant");
		return row;
	}

	void Workbench::set_book_side(service::OrderSide side)
	{
		if (!book_side.set(side)) return;
		book_scroll.set(0);
		if (auto& sale = book->value) post.suggest(sale->book.get(), side, lot_size());
	}

	void Workbench::set_lot(unsigned lot)
	{
		if (lot_size.set(lot)) post.suggest(book->value ? book->value->book.get() : nullptr, book_side(), lot);
	}

	void Workbench::start_order(service::OrderSide side)
	{
		auto sale = book->value;
		if (!sale || !sale->book || !navigation->listing()) return;
		auto& listing = *navigation->listing();
		if (listing.resolve_component ? listing.id != sale->component : listing.slug != sale->slug) return;
		if (!account->error.empty() || account->loading) return;
		if (!account->value || account->value->account.empty())
		{
			select(Page::market);
			return;
		}
		auto& v = variant();
		auto& item = sale->book->item;
		if (!can_list(item, v)) return;
		auto lot = item.bulk_tradable ? lot_size() : 1u;
		edit({{}, item.item_id, side, 0, lot, true, v.rank, v.charges, v.amber_stars, v.cyan_stars,
				 item.bulk_tradable ? std::optional(lot) : std::nullopt, v.subtype},
			Intent::save, item.name.empty() ? listing.name : item.name);
	}

	void Workbench::edit(service::MarketOrder order, Intent intent, std::string title)
	{
		auto& owner = account->value;
		if (!owner || owner->account.empty() || !owner->unresolved.empty() || market_busy()) return;
		if (!order.id.empty() && !std::ranges::contains(owner->orders, order))
		{
			banner.set("Orders changed. Select the current order.");
			return;
		}
		OrderDraft next;
		next.owner = owner->account;
		next.expected = owner->cursor;
		next.order = std::move(order);
		next.title = std::move(title);
		next.intent = intent;
		next.prepare();
		if (intent == Intent::save)
		{
			if (next.order.id.empty())
			{
				if (!book->value || !book->value->book || book->value->book->item.item_id != next.order.item) return;
				next.item = book->value->book->item;
				next.price = post.price();
				next.quantity = post.quantity();
			}
			else if (auto items = order_items->value)
			{
				if (auto it = items->find(next.order.item); it != items->end()) next.item = it->second.item;
			}
		}
		order_edit_scroll.set(0);
		draft.set(std::move(next));
		validation.set("");
		navigate([](Navigation& n) { n.present(Layer::modal); });
	}

	void Workbench::submit()
	{
		auto& d = draft();
		auto& owner = account->value;
		if (!owner || account->loading || !account->error.empty() || owner->account != d.owner ||
			owner->cursor != d.expected || !owner->unresolved.empty())
		{
			validation.set("Orders changed. Reopen this order.");
			return;
		}
		auto row = d.checked();
		if (!row)
		{
			validation.set(row.error());
			return;
		}
		service::EditOrders request{service::mutation_id(), d.owner, d.expected, {}};
		if (d.intent == Intent::remove) request.change = service::RemoveOrder{row->id};
		else if (d.intent == Intent::close) request.change = service::CloseOrder{row->id, row->quantity};
		else request.change = *row;
		auto identity = request.identity;
		if (!update({std::move(request)}))
		{
			validation.set(banner());
			return;
		}
		if (d.intent == Intent::save && row->id.empty())
		{
			post.issue.set("");
			post.submitted.emplace(std::move(identity), d.title, std::move(*row), owner);
		}
		navigate([](Navigation& n) { n.escape(); });
	}
} // namespace retinue::wfgui
