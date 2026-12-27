module;
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.poe2.companion.overlay:item_body_p;
import retinue.poe2.companion.presentation;
import :form_p;
import :item_style_p;
import :range_input_p;
import :waystone_modifiers_p;

namespace retinue::poe2::companion::views
{
	using namespace ui;

	constexpr Color itemLabel{0xff7f7f7f};
	constexpr Color highlight{0xff393836};

	struct ModifierChoice
	{
		bool included, tier;
		auto body(auto label, ButtonState state) const
		{
			return filter_label(std::move(label), included, state)
			    .width(tier ? 332. : 397.)
			    .width(400)
			    .padding(Edge::vertical, 1.5);
		}
	};

	struct DisclosureStyle
	{
		auto body(auto label, ButtonState state) const
		{
			return std::move(label).foregroundStyle(ink).opacity(state.isHovered || state.isPressed ? 1. : .4);
		}
	};

	struct ItemBody : View
	{
		bool rail;
		std::optional<unsigned> listing{};
		bool operator==(ItemBody const&) const = default;

		auto line(auto text, auto side) const
		{
			return HStack({.spacing = 12})
			{
				std::move(text).width(400);
				if (rail)
				{
					side().width(132);
				}
			};
		}
		auto body() const
		{
			auto& m = windowState();
			auto& t = m.trade_view;
			auto& d = t.draft;
			auto& item = shown_item(t, listing);
			auto [frame, color] = style(item.rarity);
			auto divider = [&]
			{
				return sprite(frame + "-divider", 177, 6).frame({.width = 400, .height = 10});
			};
			bool level = d.level.min || d.level.max;
			bool rare = d.rarity != "any";
			bool rarity = item.rarity == "Normal" || item.rarity == "Magic" || item.rarity == "Rare";
			bool warnings = !listing && m.panel == Panel::inspect && waystone(item);
			auto active = [&](auto& row) -> trade::Filter const*
			{
				for (auto& g : d.groups)
					for (auto& stat : g.filters)
						if (stat.id == row.id || (!row.explicit_id.empty() && row.explicit_id == stat.id)) return &stat;
				return nullptr;
			};
			auto levelRange = d.level;
			if (!level) levelRange.min = item.level;
			auto kind = [&](unsigned i) -> std::string_view
			{
				auto& row = item.modifiers[i];
				if (rail && !row.explicit_id.empty() && t.filter_id(row) == row.explicit_id) return "explicit";
				return row.section;
			};
			std::vector<unsigned> order;
			ModDisclosure disclosure{t.mod_display};
			for (unsigned i = 0; !warnings && i < item.modifiers.size(); ++i)
			{
				auto& row = item.modifiers[i];
				if (row.section == "property") continue;
				auto* f = rail ? active(row) : nullptr;
				if (!rail || disclosure.include(row, f && !f->disabled)) order.push_back(i);
			}
			if (rail)
			{
				auto group = [&](unsigned i)
				{
					auto section = kind(i);
					if (section == "explicit") return 1;
					if (section == "fractured") return 2;
					if (section == "crafted") return 3;
					if (section == "desecrated") return 4;
					return section == "pseudo" ? 5 : 0;
				};
				std::ranges::stable_sort(order, {}, group);
			}
			auto next = disclosure.next();
			auto property_line = [&](trade::Property const& prop, bool requirement)
			{
				auto i = prop.modifier.value_or(0);
				auto* row = rail && prop.modifier && i < item.modifiers.size() ? &item.modifiers[i] : nullptr;
				auto* f = row ? active(*row) : nullptr;
				bool enabled = f && !f->disabled;
				auto end = prop.values.empty() ? 0u : prop.values.back().end;
				return line(
					Button(perform(&Model::select_modifier, i)) {
						HStack()
						{
							if (requirement)
							{
								caption("Requires ", itemLabel, 14.4, 1);
							}
							rows(prop.values,
								[&](auto& span, unsigned n)
								{
									auto start = n ? prop.values[n - 1].end : 0u;
									return HStack()
									{
										if (start < span.start)
										{
											caption(prop.text.substr(start, span.start - start), itemLabel, 14.4, 1);
										}
										caption(prop.text.substr(span.start, span.end - span.start),
											property_color(span.kind), 14.4, 1);
									};
								});
							if (end < prop.text.size())
							{
								caption(prop.text.substr(end), itemLabel, 14.4, 1);
							}
						};
					}.buttonStyle(ItemChoice{enabled})
						.allowsHitTesting(row != nullptr),
					[&]
					{
						return Group()
						{
							if (row)
							{
								range(mod_min + 2 * i, f ? f->bounds : t.bounds(*row), enabled);
							}
						};
					});
			};
			return VStack({.alignment = HorizontalAlignment::leading})
			{
				if (rarity)
				{
					line(
						Button(perform(&Model::toggle_rarity)) {
							HStack()
							{
								caption("Item Rarity: ", itemLabel, 14.4, 1);
								caption(item.rarity, color, 14.4, 1);
							};
						}.buttonStyle(ItemChoice{(rail || listing) && rare})
							.allowsHitTesting(rail),
						[&]
						{
							return dropdown(d.rarity.empty() ? item.rarity :
											rare             ? d.rarity :
															   "Any",
								Picker::rarity, 116, 19);
						});
				}
				if (item.level != 0)
				{
					line(
						Button(perform(&Model::toggle_level)) {
							HStack()
							{
								caption("Item Level: ", itemLabel, 14.4, 1);
								caption(std::to_string(item.level), {0xffffffff}, 14.4, 1);
							};
						}.buttonStyle(ItemChoice{(rail || listing) && level})
							.allowsHitTesting(rail),
						[&] { return range(level_min, levelRange, level); });
				}
				if (rail)
				{
					rows(item.requirements, [&](auto& prop, unsigned) { return property_line(prop, true); });
				}
				else if (!item.requirements.empty())
				{
					property_line(requirement_summary(item), true);
				}
				if (!item.properties.empty())
				{
					if (rarity || item.level || !item.requirements.empty())
					{
						divider();
					}
					rows(item.properties, [&](auto& prop, unsigned) { return property_line(prop, false); });
				}
				if (warnings && !item.modifiers.empty())
				{
					divider();
					WaystoneModifiers{};
				}
				ForEach(order, std::identity{},
					[&, previous = std::string_view{}](unsigned i) mutable
					{
						auto& row = item.modifiers[i];
						auto section = kind(i);
						bool special = section == "desecrated" || section == "fractured" || section == "crafted";
						bool separate = previous.empty() || (!special && previous != section);
						previous = section;
						auto* f = active(row);
						bool usable = rail && !row.id.empty() && row.resolution == "resolved";
						bool enabled = usable && f && !f->disabled;
						auto limits = f ? f->bounds : t.bounds(row);
						bool tier = row.tier && !listing;
						auto prefix = row.affix == "Prefix", suffix = row.affix == "Suffix";
						auto label = std::string(prefix ? "P" : suffix ? "S" : "T") + std::to_string(row.tier);
						auto text = row.text;
						if (!rail && !listing && row.best_tier && row.best_tier < row.tier)
							text += " [Best T" + std::to_string(row.best_tier) + "]";
						return VStack({.alignment = HorizontalAlignment::leading})
						{
							if (separate)
							{
								divider();
							}
							line(
								ZStack() {
									Button(perform(&Model::select_modifier, i))
									{
										caption(text, section == "mutated" ? Color{0xffad3340} : blue, 14.4, 1)
											.multiline();
									}
									.buttonStyle(ModifierChoice{enabled, tier}).allowsHitTesting(usable);
									if (tier)
									{
										caption(label,
											prefix ? Color{0xffec7676} :
											suffix ? Color{0xff7aaff1} :
													 dim,
											12)
											.frame({.width = 384, .alignment = Alignment::leading});
									}
								}.width(400)
									.background(section == "desecrated" ? Color{0x243e640f} : Color{})
									.help(modifier_hint(row, rail)),
								[&]
								{
									return Group()
									{
										if (usable && (limits.min || limits.max || row.value))
										{
											range(mod_min + 2 * i, limits, enabled);
										}
									};
								});
						};
					});
				if (next)
				{
					Button(perform(&Model::reveal_modifiers, *next))
					{
						HStack({.spacing = 2})
						{
							if (*next == ModDisplay::exact || !disclosure.hidden)
							{
								exchange_mark(16);
							}
							else
							{
								chevron(*next == ModDisplay::compact).width(16);
							}
							Text(disclosure.label()).font({.size = 12, .family = 3});
						}
						.height(24);
					}
					.buttonStyle(DisclosureStyle{}).padding(Edge::top, 2).width(400);
				}
				if (!item.conditions.empty())
				{
					divider();
				}
				rows(item.conditions,
					[&](auto& flag, unsigned i)
					{
						bool filterable = flag != "Unmodifiable" && flag != "Fractured Item";
						auto opposite = opposite_condition(flag);
						bool inverted = rail && !opposite.empty() && std::ranges::contains(d.conditions, opposite);
						bool selected = inverted || ((rail || listing) && std::ranges::contains(d.conditions, flag));
						auto tone = flag == "Cultivated Vaal Unique"                      ? Color{0xffad3340} :
						            flag.ends_with("Corrupted") || flag == "Unidentified" ? warning :
						                                                                    blue;
						return line(
							Button(perform(&Model::toggle_condition, i)) { caption(flag, tone, 14.4, 1); }
								.buttonStyle(ItemChoice{selected})
								.allowsHitTesting(rail && filterable),
							[&]
							{
								return Group()
								{
									if (!opposite.empty())
									{
										dropdown(inverted ? "No" : "Yes", Picker::condition, 116, 19, i);
									}
								};
							});
					});
			}
			.padding({.top = 6}).frame({.width = (rail ? 544. : 400.), .alignment = Alignment::leading});
		}
	};
} // namespace retinue::poe2::companion::views
