module;
#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app;

namespace retinue::wfgui
{
	ui::Binding<std::string> MarketLookup::binding()
	{
		return text.binding().onChange([this](auto const&) { request(false); });
	}

	void MarketLookup::find()
	{
		editor.sync(binding());
		editor.select_all();
		editing.set(true);
	}

	void MarketLookup::dismiss()
	{
		term.set({});
		submission = 0;
		selected.set({});
		matches.set({});
	}

	void MarketLookup::request(bool submit)
	{
		std::string_view input = text();
		auto first = input.find_first_not_of(" \n\r\t");
		if (first == input.npos) return dismiss();
		input = input.substr(first, input.find_last_not_of(" \n\r\t") - first + 1);
		if (submit) ++submission;
		else submission = 0;
		term.set(std::string(input));
		selected.set({});
		matches.set({});
	}

	void MarketLookup::publish(Feed<Rows> const& feed)
	{
		if (term().empty()) return;
		if (matches->value != feed.value) selected.set({});
		matches.set(feed);
	}

	void MarketLookup::move(bool forward)
	{
		auto& rows = matches->value;
		if (!rows || rows->empty()) return;
		auto last = unsigned(rows->size() - 1);
		auto current = selected();
		if (!current) selected.set(forward ? 0u : last);
		else if (forward) selected.set(std::min(last, *current + 1));
		else if (*current) selected.set(*current - 1);
	}

	void Workbench::submit_lookup()
	{
		auto index = lookup.selected();
		auto rows = lookup.matches->value;
		if (index && rows && *index < rows->size())
		{
			auto& result = (*rows)[*index];
			prices({{}, result.name, result.slug});
		}
		else lookup.request(true);
	}

	bool Workbench::editor_key(ui::TextInput const& editor, session::Key const& key)
	{
		if (editor != lookup.editor || key.control || key.alt) return false;
		using enum session::Key::Code;
		if (lookup.term().empty()) return false;
		if (key.code == escape) lookup.dismiss();
		else if (key.code == up || key.code == down) lookup.move(key.code == down);
		else return false;
		return true;
	}

	void Workbench::prices(ItemTarget item, service::OrderSide side, unsigned lot)
	{
		if (navigation->layer() == Layer::modal) return;
		lookup.dismiss();
		lookup.text.set(item.name);
		if (item.slug.empty() && !item.resolve_component)
		{
			navigate([](Navigation& n) { n.show(Rail::market); });
			lookup.find();
			lookup.request(true);
			return;
		}
		lookup.editing.set(false);
		desktop.refresh_account();
		variant.set(item.variant);
		lot_size.set(lot);
		post.reset(lot);
		book.set({});
		book_item.set({});
		book_side.set(side);
		book_scroll.set(0);
		navigate([&](Navigation& n) { n.prices(std::move(item)); });
	}

	void Workbench::open_market(std::string_view slug)
	{
		if (service::valid_slug(slug)) website = "https://warframe.market/items/" + std::string(slug);
	}

	std::string trade_whisper(service::PublicBook::Offer const& offer, std::string_view item, service::OrderSide side)
	{
		auto clean = [](std::string_view s)
		{
			return !s.empty() && std::ranges::none_of(s, [](unsigned char c) { return c < 32 || c == 127; });
		};
		auto& v = offer.variant;
		if (!clean(offer.user) || !clean(item) || !v.valid() || !offer.platinum || !offer.per_trade ||
			offer.per_trade > 6)
			return {};
		auto details = v.subtype;
		auto add = [&](std::string_view name, std::optional<unsigned> n)
		{
			if (!n) return;
			if (!details.empty()) details += ", ";
			details += std::format("{} {}", name, *n);
		};
		add("Rank", v.rank);
		add("Charges", v.charges);
		add("Amber stars", v.amber_stars);
		add("Cyan stars", v.cyan_stars);
		if (!details.empty()) details = " (" + details + ")";
		auto lot = offer.per_trade > 1 ? std::format(" x{}", offer.per_trade) : std::string{};
		return std::format("/w {} Hi! I want to {}:{} \"{}{}\" for {} platinum. (warframe.market)", offer.user,
			side == service::OrderSide::sell ? "buy" : "sell", lot, item, details, offer.platinum);
	}

	void Workbench::whisper(std::string const& message)
	{
		if (!message.empty() && !copy_text(message)) banner.set("Could not copy the trade whisper");
	}
} // namespace retinue::wfgui
