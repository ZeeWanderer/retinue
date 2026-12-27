module;
#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>

module retinue.wfgui.app:progress_p;
import :model;
import :style_p;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Completion
	{
		std::string text;
		std::optional<unsigned> value, total;
		std::string percent() const
		{
			if (!value || !total || !*total) return "--";
			return std::format("{:.0f}%", 100. * *value / *total);
		}
		std::string fraction() const
		{
			if (!value) return "--";
			return std::to_string(*value) + "/" + (total ? std::to_string(*total) : "--");
		}
	};

	struct Breakdown
	{
		std::string title, image;
		std::array<Completion, 4> rows{};
		std::string percent() const
		{
			Completion sum{"", 0, 0};
			for (auto& row : rows)
			{
				if (row.text.empty()) continue;
				if (!row.value || !row.total) return "--";
				*sum.value += *row.value;
				*sum.total += *row.total;
			}
			return sum.percent();
		}
	};

	inline std::array<Breakdown, 3> breakdown(
		Progress const& progress, bool observed, service::MasterySummary const* facts)
	{
		std::array panels{Breakdown{"Game content", "ui/summary_game"}, Breakdown{"Star Chart", "ui/summary_star"},
			Breakdown{"Intrinsics", "ui/summary_intrinsics"}};
		constexpr std::array titles{"Warframes / Archwings", "Weapons", "Companions"};
		for (int i = 0; i < 3; ++i)
		{
			auto& group = progress.groups[i];
			auto& row = panels[0].rows[i];
			row.text = titles[i];
			if (observed) row.value = group.mastered;
			if (group.total) row.total = group.total;
		}
		auto& nodes = panels[1].rows;
		nodes[0].text = "Normal";
		nodes[1].text = "Junctions";
		nodes[2].text = "Steel Path";
		nodes[3].text = "Steel P. junctions";
		if (facts && facts->chart)
		{
			auto& c = *facts->chart;
			nodes[0].value = c.normal;
			nodes[1].value = c.junctions;
			nodes[2].value = c.steel;
			nodes[3].value = c.steel_junctions;
			nodes[0].total = nodes[2].total = c.nodes_total;
			nodes[1].total = nodes[3].total = c.junctions_total;
		}
		panels[2].rows[0] = {"Railjack", facts ? facts->railjack : std::nullopt, 50};
		panels[2].rows[1] = {"Duviri", facts ? facts->duviri : std::nullopt, 40};
		return panels;
	}

	struct MasteryProgress : View
	{
		double width;
		bool compact() const
		{
			return width < 718;
		}
		double height() const
		{
			return compact() ? 164 : 204;
		}

		auto panel_view(Breakdown const& panel, double span) const
		{
			auto row = [&](Completion const& r)
			{
				return HStack({.spacing = 4})
				{
					label(r.text, 14, muted).frame({.width = span - 133, .alignment = Alignment::leading});
					label(r.percent(), 14, bright).frame({.width = 41, .alignment = Alignment::trailing});
					label(r.fraction(), 14).frame({.width = 68, .alignment = Alignment::trailing});
				}
				.frame({.width = span, .height = 20});
			};
			return VStack({.spacing = 2})
			{
				if (!compact())
				{
					HStack({.spacing = 6})
					{
						icon(panel.image, 22);
						label(panel.title, 16);
						label(panel.percent(), 16, bright);
					}
					.frame({.width = span, .height = 36}).background(hover, {.cornerRadius = 8});
				}
				row(panel.rows[0]);
				row(panel.rows[1]);
				if (!panel.rows[2].text.empty())
				{
					row(panel.rows[2]);
				}
				if (!panel.rows[3].text.empty())
				{
					row(panel.rows[3]);
				}
			}
			.frame({.width = span, .height = compact() ? 86. : 136., .alignment = Alignment::top})
				.background(tile, {.cornerRadius = 8});
		}

		auto body() const
		{
			auto w = app();
			auto m = &w->collection(Page::mastery);
			auto& catalog = m->catalog();
			auto& stock = w->arsenal->value;
			auto& facts = w->mastery->value;
			auto progress = catalog ? catalog->progress : Progress{};
			auto panels = breakdown(progress, stock && stock->equipment_observed, facts.get());
			auto selected = m->summary_panel();
			auto tab = [&](unsigned i)
			{
				auto& panel = panels[i];
				return Button(panel.title, [m, i] { m->summary_panel.set(i); })
				    .buttonStyle(Pill{(width - 8) / 3, i == selected, 26})
				    .help(panel.title + " " + panel.percent());
			};
			auto level = stock && stock->profile ? stock->profile->level : std::nullopt;
			auto badge = level ? w->image(std::to_string(*level) + ".webp", service::ImageSource::wf_level) : nullptr;
			double badge_size = compact() ? 38 : 54;
			auto rank = facts ? facts->rank : std::nullopt;
			auto pct = rank ? std::min(1., double(rank->current) / rank->required) : 0.;
			auto extra = rank ? std::min(1., pct + double(progress.favored) / rank->required) : 0.;
			auto prices = w->pending_prices();
			double track = width - (compact() ? 82 : 134);
			double top = compact() ? 40 : 60;
			double bar = compact() ? 9 : 17;
			auto info = rank                ? std::format("{} / {} XP", rank->current, rank->required) :
			            w->mastery->loading ? std::string("Loading mastery...") :
			                                  std::string("Mastery XP unavailable");
			return VStack({.spacing = compact() ? 6. : 8.})
			{
				HStack({.spacing = 6})
				{
					label(level ? std::to_string(*level) : "--", compact() ? 26 : 48).width(compact() ? 32 : 62);
					Image(badge)
						.placeholder(w->resources.icons.at("ui/mastery_rank"))
						.scaledToFit()
						.frame({.width = badge_size, .height = badge_size});
					VStack({.spacing = 4})
					{
						HStack({.spacing = 4})
						{
							label(rank ? std::format("{:.0f}%", 100 * pct) : "--", compact() ? 14 : 17).width(52);
							Spacer();
							label(info, compact() ? 14 : 17);
							Spacer();
							if (prices)
							{
								icon("warframe/platinum", 16)
									.help(std::format("Refreshing {} price{}", prices, prices == 1 ? "" : "s"))
									.inspectionID<"mastery.prices.loading">();
							}
							else
							{
								Rectangle{}.fill(Color{}).frame({.width = 16, .height = 16});
							}
						}
						.width(track);
						ZStack(Alignment::leading)
						{
							Rectangle{}.fill(tile).frame({.width = track, .height = bar});
							if (extra > pct)
							{
								Rectangle{}.fill(gold).frame({.width = track * extra, .height = bar});
							}
							if (pct > 0)
							{
								Rectangle{}.fill(accent).frame({.width = track * pct, .height = bar});
							}
						}
						.clipShape(RoundedRectangle{bar / 2}).help(std::format("Favorites: +{} XP", progress.favored));
					}
					.width(track);
				}
				.frame({.width = width, .height = top});
				if (compact())
				{
					HStack({.spacing = 4})
					{
						tab(0);
						tab(1);
						tab(2);
					}
					.inspectionID<"mastery.tabs">();
					panel_view(panels[selected], width);
				}
				else
				{
					HStack({.spacing = 8})
					{
						panel_view(panels[0], (width - 16) * .40);
						panel_view(panels[1], (width - 16) * .33);
						panel_view(panels[2], (width - 16) * .27);
					};
				}
			}
			.frame({.width = width, .height = height()}).inspectionID<"mastery.summary">();
		}
	};
} // namespace retinue::wfgui::views
