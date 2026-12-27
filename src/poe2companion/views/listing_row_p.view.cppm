module;
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:listing_row_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :listing_price_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	constexpr double listing_width = 394;

	enum class Cell
	{
		price,
		pay,
		receive,
		lots,
		method,
		stock,
		ilvl,
		required,
		gem,
		sockets,
		quality,
		dps,
		account,
		listed,
		copy,
		stats
	};
	struct Column
	{
		Cell kind;
		double width;
		const char* title;
		const char* sort{};
	};
	using ListingColumns = std::shared_ptr<std::vector<Column> const>;

	inline ListingColumns listing_columns(Trade const& t, bool market)
	{
		auto fields = std::make_shared<std::vector<Column>>();
		if (!t.results) return fields;
		auto& rows = t.results->listings;
		auto add = [&](Cell kind, double w, const char* title = "", const char* sort = nullptr)
		{
			fields->push_back({kind, w, title, sort});
		};
		if (t.exchange)
		{
			bool single = t.book.sortable;
			if (market)
			{
				add(Cell::pay, 121, "Pay", single ? "price" : nullptr);
				add(Cell::receive, 121, "Receive");
				add(Cell::stock, 64, "Stock", single ? "stock" : nullptr);
				add(Cell::lots, 88, "Lots");
				return fields;
			}
			else
			{
				add(Cell::copy, 24);
				add(Cell::price, 124, "Price", single ? "price" : nullptr);
			}
			add(Cell::stock, 64, "Stock", single ? "stock" : nullptr);
		}
		else
		{
			if (market && std::ranges::any_of(rows, [](auto& l) { return !l.stat_ids.empty(); })) add(Cell::stats, 24);
			add(Cell::price, 90, "Price", "price");
			if (std::ranges::contains(rows, "secure", &trade::Listing::method) &&
				std::ranges::contains(rows, "whisper", &trade::Listing::method))
				add(Cell::method, 14);
			if (t.item && t.item->rarity == "Gem")
			{
				add(Cell::gem, 44, "LvL", "gem_level");
				add(Cell::sockets, 44, "S+", "gem_sockets");
			}
			else if (t.item && t.item->rarity == "Unique")
			{
				add(Cell::required, 50, "rLvL", "lvl");
			}
			else
			{
				add(Cell::ilvl, 50, "iLvL", "ilvl");
			}
			if (t.item && t.item->category.starts_with("weapon.")) add(Cell::dps, 52, "DPS", "dps");
			else add(Cell::quality, 52, "Q%", "quality");
		}
		constexpr double listed = 72;
		double remaining = listing_width - listed;
		for (auto& field : *fields) remaining -= field.width;
		add(Cell::account, remaining, "Account");
		add(Cell::listed, listed, "Listed", t.exchange ? nullptr : "indexed");
		return fields;
	}

	inline auto column(std::string title, double width, Color color = dim, unsigned family = 3, bool leading = false)
	{
		return caption(title, color, 12, family)
		    .minimumScaleFactor(.85)
		    .frame({.width = width, .height = 31, .alignment = leading ? Alignment::leading : Alignment::center})
		    .clipped();
	}

	inline auto listed(std::uint64_t indexed, double width)
	{
		return TimelineView(
			[indexed, width](TimelineContext& tick)
			{
				using namespace std::chrono;
				std::string label = "-";
				if (indexed)
				{
					auto wall = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
					auto elapsed = std::max<std::int64_t>(0, wall - std::int64_t(indexed));
					auto unit = elapsed >= 86400000 ? 86400000 :
					            elapsed >= 3600000  ? 3600000 :
					            elapsed >= 60000    ? 60000 :
					                                  1000;
					auto suffix = unit == 86400000 ? "d" : unit == 3600000 ? "h" : unit == 60000 ? "m" : "s";
					label = std::format("{}{} ago", elapsed / unit, suffix);
					tick.next = tick.now + milliseconds(unit - elapsed % unit);
				}
				return column(label, width);
			});
	}

	inline auto price_cell(Column c, Trade const& t, unsigned index, unsigned offer)
	{
		auto& row = t.results->listings[index];
		if (!t.exchange)
			return ListingPrice{.number = amount(row.amount),
				.currency = row.currency,
				.equivalent = t.equivalent(index),
				.width = c.width,
				.ratio = false};
		auto& quote = row.offers[offer];
		auto unit = quote.amount / quote.lot;
		auto number = unit < 1 ? std::format("{:.1f} \u2194 1", 1 / unit) : std::format("{:.1f}", unit);
		return ListingPrice{
			.number = std::move(number), .currency = quote.pay, .equivalent = {}, .width = c.width, .ratio = unit < 1};
	}

	inline std::string value(Cell kind, trade::Listing const& row)
	{
		auto integer = [](std::optional<unsigned> v)
		{
			return v ? std::to_string(*v) : "";
		};
		switch (kind)
		{
		case Cell::ilvl: return row.item.level ? std::to_string(row.item.level) : "";
		case Cell::required: return integer(row.required_level);
		case Cell::gem: return integer(row.gem_level);
		case Cell::sockets: return integer(row.sockets);
		case Cell::quality: return std::to_string(row.quality) + "%";
		case Cell::dps: return row.dps ? amount(row.dps) : "-";
		default: return {};
		}
	}

	inline auto method_icon(std::string const& method)
	{
		paint::Path shape;
		if (method == "secure")
		{
			shape.move(2, 1)
				.line(11, 1)
				.line(11, 11)
				.line(2, 11)
				.line(2, 8)
				.line(3, 8)
				.line(3, 10)
				.line(10, 10)
				.line(10, 2)
				.line(3, 2)
				.line(3, 4)
				.line(2, 4)
				.close();
			shape.move(0, 5).line(5, 5).line(5, 3).line(8, 6).line(5, 9).line(5, 7).line(0, 7).close();
		}
		else if (method == "whisper")
		{
			shape.move(1, 1).line(11, 1).line(11, 9).line(6, 9).line(3, 12).line(3, 9).line(1, 9).close();
			shape.move(2, 2).line(2, 8).line(10, 8).line(10, 2).close();
		}
		return Path{shape}.fill(dim).frame({.width = 12, .height = 12});
	}

	// Within one publication pages only append. Replacements get new grid
	// identities, so a held click never transfers to another seller.
	struct ListingActions
	{
		unsigned index;
		std::uint64_t stamp = host().model->generation, batch = windowState().trade_view.publication;
		std::optional<Pane> pane = inherited<WindowPane>();

		bool current(Model const& state) const
		{
			auto& t = state.front().trade_view;
			return state.trade_active() && pane == state.foreground && stamp == state.generation &&
			       batch == t.publication && t.results && index < t.results->listings.size() && t.expanded &&
			       t.picker == Picker::none;
		}

		auto operator()(auto operation, auto... args) const
		{
			return [&p = host(), target = *this, operation, args...]
			{
				p.model.update(
					[&](Model& owner)
					{
						if (!target.current(owner)) return false;
						owner.status.clear();
						(owner.*operation)(target.index, args...);
						return true;
					});
			};
		}
	};

	struct ListingRow : View
	{
		unsigned index;
		ListingColumns fields;
		unsigned offer{};

		auto body() const
		{
			auto& p = host();
			auto& t = windowState().trade_view;
			auto& entries = t.results->listings;
			ListingActions act{index};
			auto preview = [&p, act, i = index](bool inside)
			{
				auto& owner = p.model();
				if (!act.current(owner)) return;
				if (!inside)
				{
					if (owner.front().comparison() == i) owner.front().comparison.set({});
				}
				else if (!owner.front().detail && !owner.front().trade_view.exchange)
				{
					owner.front().comparison.set(i);
				}
			};
			auto& l = entries[index];
			return VStack()
			{
				HStack()
				{
					ForEach(
						*fields, [](Column c) { return unsigned(c.kind); },
						[&](Column c)
						{
							return Group()
							{
								if (c.kind == Cell::account)
								{
									Button(act(&Model::copy_whisper))
									{
										column(l.account, c.width, l.online ? dim : Color{0xff7f7f7f}, 3, true);
									}
									.disabled(l.whisper.empty() || t.exchange)
										.help(l.whisper.empty() || t.exchange ? "" : "Copy whisper");
								}
								else if (c.kind == Cell::stock)
								{
									column(std::to_string(l.offers[offer].stock), c.width);
								}
								else if (c.kind == Cell::listed)
								{
									listed(l.indexed_ms, c.width);
								}
								else if (c.kind == Cell::method)
								{
									method_icon(l.method)
										.frame({.width = c.width, .height = 31})
										.help(l.method == "secure"  ? "Instant Buyout" :
											  l.method == "whisper" ? "In Person Trade" :
																	  "");
								}
								else if (c.kind == Cell::stats)
								{
									Button(act(&Model::add_listing_stats))
									{
										caption("+", ink, 17, 2)
											.frame({.width = 21, .height = 21})
											.border(edge, {.cornerRadius = 3});
									}
									.buttonStyle(RowButton{})
										.opacity(l.stat_ids.empty() ? 0. : 1.)
										.disabled(l.stat_ids.empty() || t.results->stale || t.fetching() ||
												  t.busy(Interest::listing_stats))
										.frame({.width = c.width, .height = 31})
										.help(l.stat_ids.empty() ? "" : "Add this item's stats as a group");
								}
								else if (c.kind == Cell::copy)
								{
									Button(act(&Model::copy_price, offer))
									{
										ZStack()
										{
											Rectangle{}
												.fill(stone)
												.frame({.width = 7, .height = 10})
												.border(dim)
												.offset({-2, -2});
											Rectangle{}
												.fill(stone)
												.frame({.width = 7, .height = 10})
												.border(ink)
												.offset({2, 2});
										}
										.frame({.width = 21, .height = 21}).border(edge, {.cornerRadius = 3});
									}
									.buttonStyle(RowButton{})
										.frame({.width = c.width, .height = 31})
										.help("Copy price note");
								}
								else if (c.kind == Cell::price && !windowState().item())
								{
									Button(act(&Model::show_listing))
									{
										price_cell(c, t, index, offer);
									};
								}
								else if (c.kind == Cell::price)
								{
									price_cell(c, t, index, offer);
								}
								else
								{
									column(value(c.kind, l), c.width);
								}
							};
						});
				};
				Rectangle{}.fill({0xff23221d}).frame({.width = listing_width, .height = 1});
			}
			.onHover(preview);
		}
	};
} // namespace retinue::poe2::companion::views
