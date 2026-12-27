module;
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.wfgui.app:missions_p;
import :model;
import :style_p;
import :timers_p;
import :alert_rules_p;
import retinue.protocol.warframe.alerts;

namespace retinue::wfgui::views
{
	using namespace ui;

	struct Missions : View
	{
		Size size;
		static std::string location(std::string_view node)
		{
			// The catalog supplies "Node (Planet)". Keep the full node in help.
			auto start = node.rfind('(');
			if (start != node.npos && node.ends_with(')') && start + 2 < node.size())
				return std::string(node.substr(start));
			return "(" + std::string(node) + ")";
		}
		static std::string mission(std::string const& value)
		{
			if (value == "Mobile Defense") return "Mobile Def.";
			if (value == "Exterminate") return "Extermin.";
			if (value == "Interception") return "Intercep.";
			if (value == "Hive Sabotage") return "Hive";
			return value;
		}
		struct Group
		{
			std::string tier;
			std::vector<service::Fissure const*> rows;
		};
		static auto groups(service::Fissures const& list, Difficulty mode)
		{
			std::vector<Group> result;
			for (auto name : {"Lith", "Meso", "Neo", "Axi", "Requiem", "Omnia", "Vanguard"})
				result.push_back({name, {}});
			for (auto& row : list.items)
			{
				if (mode != Difficulty::all && row.hard != (mode == Difficulty::steel)) continue;
				auto group = std::ranges::find(result, row.tier, &Group::tier);
				if (group == result.end()) result.push_back({row.tier, {&row}});
				else group->rows.push_back(&row);
			}
			std::erase_if(result, [](auto& group) { return group.rows.empty(); });
			return result;
		}

		static auto missions(Group const& group, double width, service::Notifications const* policy)
		{
			auto w = app();
			auto family = fissure_family(group.tier);
			auto path = family && *family != Family::all && *family != Family::vanguard ?
			                "activity/" + std::string(family_keys[unsigned(*family)]) :
			            family == Family::all ? "activity/omnia" :
			                                    "ui/nav_relic";
			// Input can still target the previous frame at the expiry boundary.
			auto jump = [w, family](std::uint64_t expiry)
			{
				if (family && expiry > wall_ms()) w->drops(*family);
			};
			auto row = [jump, family, width, policy](service::Fissure const* f)
			{
				auto match =
					policy && policy->mode != service::Mode::off &&
					std::ranges::any_of(policy->filters, [&](auto& filter) { return service::matches(*f, filter); });
				auto color = match ? Color{0xffc888e1} : ink;
				return Button([jump, expiry = f->expiry_ms] { jump(expiry); })
				{
					HStack({.spacing = 5})
					{
						icon(f->hard ? "ui/steel" : "ui/normal", 15);
						HStack({.spacing = 5})
						{
							Text(mission(f->mission))
								.font(Font{13, 1})
								.foregroundStyle(color)
								.truncationMode(TruncationMode::tail);
							label(location(f->node), 12.5, color);
						}
						.frame({.width = width - 155, .alignment = Alignment::leading}).clipped();
						countdown(f->expiry_ms, 62, 12.5, color);
					}
					.frame({.width = width - 64, .height = 25});
				}
				.buttonStyle(Tint{})
					.allowsHitTesting(family.has_value())
					.help(f->mission + " at " + f->node + (f->hard ? " (Steel Path)" : ""));
			};
			auto height = std::max(55., group.rows.size() * 25. + 12);
			auto last = std::ranges::max(group.rows, {}, &service::Fissure::expiry_ms);
			return HStack({.spacing = 4})
			{
				Button([jump, expiry = last->expiry_ms] { jump(expiry); })
				{
					icon(path, 40).frame({.width = 52, .height = height - 6});
				}
				.buttonStyle(Tint{}).allowsHitTesting(family.has_value()).help(group.tier + " fissures");
				VStack()
				{
					ForEach(group.rows, [](auto* f) { return std::hash<std::string>{}(f->id); }, row);
				};
			}
			.frame({.width = width, .height = height}).background(panel, {.cornerRadius = 8});
		}

		auto body() const
		{
			auto w = app();
			auto& fissures = w->fissures();
			auto& policy = w->policy();
			auto issues = activity_issues(w->calendar->error, policy.error, fissures.error);
			auto list = fissures.value ? groups(*fissures.value, w->difficulty()) : std::vector<Group>{};
			auto width = size.width - 13;
			return ScrollView({.limit = size, .track = 5}, w->activity_scroll)
			{
				VStack({.spacing = 5})
				{
					ForEach(
						issues, [](auto const& issue) { return std::hash<std::string_view>{}(issue.reason); },
						[width](ActivityIssue const& issue)
						{
							auto detail = std::format("{}: {}", issue.sources, issue.reason);
							auto message =
								issue.count == 1 ? detail : std::format("{} \u00d7{}", issue.reason, issue.count);
							return label(message, 14, red).width(width).help(detail);
						});
					if (policy.value && policy.value->mode != service::Mode::off)
					{
						AlertRules{.width = width};
					}
					if (fissures.value)
					{
						ForEach(
							list, [](auto& g) { return std::hash<std::string>{}(g.tier); },
							[width, settings = policy.value.get()](auto& g) { return missions(g, width, settings); });
						if (list.empty())
						{
							label(!w->offline().empty() || fissures.loading || !fissures.error.empty() ?
									  "No active fissures in cached data" :
									  "No active fissures",
								14, muted)
								.height(55);
						}
					}
					else if (fissures.error.empty())
					{
						ForEach(
							std::views::iota(0u, 4u), [](unsigned i) { return i; },
							[width](unsigned i)
							{
								return HStack({.spacing = 12})
								{
									Circle{}.fill(tile).frame({.width = 35, .height = 35});
									Rectangle{}.fill(tile).frame({.width = width * (i % 2 ? .36 : .45), .height = 12});
									Spacer();
									Rectangle{}.fill(tile).frame({.width = 46, .height = 12});
								}
								.frame({.width = width - 28, .height = 55})
									.width(width)
									.background(panel, {.cornerRadius = 8});
							});
					}
					if (!issues.empty())
					{
						Button("Retry", [w] { w->refresh(); }).buttonStyle(Pill{92});
					}
				}
				.padding({.top = 5, .bottom = 12, .leading = 4});
			}
			.background(canvas, {.cornerRadius = 7});
		}
	};
} // namespace retinue::wfgui::views
