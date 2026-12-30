module;
#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:stock_p;
import :model;
import :style_p;
import :set_part_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	constexpr Color sell_quote{0xff6f2e43}, buy_quote{0xff1e5b50}, incomplete_quote{0xff390d0d};

	inline auto stock_quote(ItemTarget const& item, service::OrderSide side, std::optional<std::uint64_t> price,
		double width, bool set = false, bool complete = true)
	{
		auto w = app();
		bool sellers = side == service::OrderSide::sell;
		auto tint = sellers ? (complete ? sell_quote : incomplete_quote) : buy_quote;
		return Button([w, item, side] { w->prices(item, side); })
		{
			HStack()
			{
				label(set ? "SELL" : sellers ? "WTS" : "WTB", 14);
				Spacer();
				counter("warframe/platinum", price ? std::to_string(*price) : "-", 14);
			}
			.frame({.width = width - 20, .height = 35}).padding(Edge::horizontal, 10);
		}
		.buttonStyle(Tint{tint, 17.5})
			.onContextMenu([w, item](Rect box) { w->popup(item, box); })
			.help(sellers ? "View sell orders" : "View buy orders");
	}

	inline auto set_parts(service::Appraisals::Row const& row, unsigned first)
	{
		auto w = app();
		auto end = std::min(first + 3, unsigned(row.components.size()));
		return HStack({.spacing = 6})
		{
			ForEach(std::views::iota(first, end), \.self)
			{
				i in
				auto& part = row.components[i];
				SetPart{.item = {part.item, part.name, part.slug},
					.picture = w->image(part.image),
					.owned = part.owned,
					.required = part.required};
			};
		};
	}

	struct Stock : View
	{
		Card card;
		ui::ImageResource picture;
		Size size;
		bool ratio{};

		struct Details
		{
			ItemTarget item;
			std::string help, rank;
		};

		Details details() const
		{
			auto item = card.target();
			if (card.equipment) item.name += " Set";
			auto help = item.name;
			auto rank = std::string("Rank ?");
			if (auto& mod = card.upgrade)
			{
				if (mod->rank) rank = "Rank " + std::to_string(*mod->rank);
				if (mod->limit) rank += "/" + std::to_string(*mod->limit);
				help += "\n" + rank;
				if (!mod->equipped_in.empty())
				{
					help += "\nEquipped on: ";
					for (unsigned i = 0; i < mod->equipped_in.size(); ++i)
					{
						if (i) help += ", ";
						help += mod->equipped_in[i];
					}
				}
			}
			return {std::move(item), std::move(help), std::move(rank)};
		}

		auto body() const
		{
			auto [item, help, rank] = details();
			auto value = card.appraisal.get();
			bool set = bool(card.equipment);
			auto width = size.width - 111;
			auto quote_width = set ? std::min(114., width - 136) : (width - 11) / 2;
			HStack({.spacing = 5})
			{
				target_button(
					item,
					VStack({.spacing = 4}) {
						thumbnail(picture, 86);
						if (ratio && card.ratio)
						{
							counter("warframe/ducats", std::format("{:.2f}", *card.ratio), 15)
								.help("Ducats per platinum");
						}
						else if (card.ducats)
						{
							counter("warframe/ducats", amount(*card.ducats), 16);
						}
					}.frame({.width = 90, .height = 114}),
					help)
					.inspectionID<"page.item">();
				VStack()
				{
					target_button(item, label(item.name, 17).frame({.width = width, .height = 29}), help);
					HStack({.spacing = 6})
					{
						if (set && value)
						{
							VStack({.spacing = 6})
							{
								set_parts(*value, 0);
								if (value->components.size() > 3)
								{
									set_parts(*value, 3);
								}
							}
							.frame({.width = width - quote_width - 6, .height = 85});
						}
						VStack()
						{
							HStack({.spacing = 8})
							{
								label(card.quantity ? "x" + amount(*card.quantity) : "?", 14);
								auto vault = value ? value->vaulted : std::optional<bool>{};
								bool vaultable = set || item.name.contains(" Prime") ||
								                 item.id.contains("/Projections/") ||
								                 (card.stack && card.stack->category == "Relics");
								if (vaultable && vault)
								{
									icon(*vault ? "warframe/vaulted" : "warframe/unvaulted", 24)
										.help(*vault ? "Vaulted" : "Unvaulted");
									if (!set)
									{
										label(*vault ? "Vaulted" : "Unvaulted", 14);
									}
								}
								if (value && value->mastered == true)
								{
									icon("warframe/owned", 20).help("Mastered");
								}
								if (card.upgrade)
								{
									label(rank, 14, muted).help(help);
									if (!card.upgrade->equipped_in.empty())
									{
										label("In use", 13, green).help(help);
									}
								}
							}
							.height(50);
							HStack({.spacing = 11})
							{
								if (!item.slug.empty())
								{
									stock_quote(item, service::OrderSide::sell, card.platinum, quote_width, set,
										card.quantity.value_or(0) > 0);
									if (!set)
									{
										stock_quote(item, service::OrderSide::buy, value ? value->bid : std::nullopt,
											quote_width);
									}
								}
							}
							.height(35);
						}
						.frame({.width = set ? quote_width : width, .height = 85});
					}
					.frame({.width = width, .height = 85});
				}
				.width(width);
			}
			.frame({.width = size.width, .height = size.height})
				.onContextMenu(item_menu(item))
				.inspectionID<"page.card">()
				.background(tile, {.cornerRadius = 20});
		}
	};
} // namespace retinue::wfgui::views
