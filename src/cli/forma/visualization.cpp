module;
#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module retinue.cli.forma;
import retinue.operations;

namespace retinue::cli::forma
{
	namespace
	{
		std::string escape(std::string_view value)
		{
			std::string result;
			for (unsigned char c : value) switch (c)
				{
				case '<': result += "&lt;"; break;
				case '>': result += "&gt;"; break;
				case '&': result += "&amp;"; break;
				default: result += c < 32 ? ' ' : char(c);
				}
			return result;
		}

		std::string ranked(auto const& item)
		{
			return item.name + (item.rank ? std::format(" (rank {})", *item.rank) : "");
		}

		struct Html
		{
			std::string out = R"html(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Forma · Retinue</title>
<style>
body{margin:auto;padding:1.25rem;max-width:58rem;background:#101416;color:#ebf1f5;font:1rem/1.4 system-ui,sans-serif;overflow-wrap:anywhere}
h1{margin:0 0 .2rem;font-size:1.55rem}section{padding:1rem 0 2.5rem}section+section{border-top:2px solid #56796e}
h2{font-size:1.15rem;margin:2rem 0 .7rem}p{color:#bdcacc;margin:.35rem 0}
table{width:100%;border-collapse:collapse;table-layout:fixed;font-variant-numeric:tabular-nums;margin:.85rem 0}
th,td{padding:.52rem;text-align:left;border-bottom:1px solid #344045}
thead{background:#222d30;color:#b6cacf;font-size:.88rem}tbody th{font-weight:500}
td:last-child,th:last-child{text-align:right}td.changed{color:#89efc5;font-weight:600}
@media(max-width:35rem){body{padding:.7rem;font-size:.9rem}th,td{padding:.45rem .2rem}}
@media print{body,thead,p,td.changed{background:white;color:black}table{break-inside:avoid}}
</style><body>)html";
			void start()
			{
				out += "<section>";
			}
			void end()
			{
				out += "</section>";
			}
			void line(std::string const& text, int level = 0)
			{
				auto tag = level == 1 ? "h1" : level == 2 ? "h2" : "p";
				out += std::format("<{0}>{1}</{0}>", tag, escape(text));
			}
			void table()
			{
				out += "<table>";
			}
			void row(std::array<std::string, 3> const& cells, bool header, bool changed)
			{
				if (header) out += "<thead>";
				out += "<tr>";
				for (int i = 0; i < 3; ++i)
				{
					auto tag = !i || header ? "th" : "td";
					out += std::format(
						"<{0}{1}>{2}</{0}>", tag, changed && i == 2 ? " class=changed" : "", escape(cells[i]));
				}
				out += "</tr>";
				if (header) out += "</thead><tbody>";
			}
			void close()
			{
				out += "</tbody></table>";
			}
			std::string finish()
			{
				return std::move(out) + "</body></html>\n";
			}
		};

		struct Svg
		{
			using Cells = std::array<std::string, 3>;
			std::string out;
			unsigned y = 16, width = 850;
			std::array<unsigned, 3> widths{};
			struct Row
			{
				Cells cells;
				bool header, changed;
			};
			std::vector<Row> rows;

			void start() {}
			void end()
			{
				y += 30;
			}
			void text(unsigned x, std::string const& v, std::string_view color, unsigned size)
			{
				out += std::format(
					R"(<text x="{}" y="{}" fill="{}" font-size="{}">{}</text>)", x, y, color, size, escape(v));
			}
			void line(std::string const& value, int level = 0)
			{
				unsigned size = level == 1 ? 22 : level == 2 ? 18 : 15;
				y += size + (level ? 18 : 8);
				width = std::max(width, 56 + unsigned(value.size()) * (size * 2 / 3));
				text(24, value, level ? "#ffffff" : "#bfced2", size);
			}
			void table()
			{
				rows.clear();
				widths = {180, 420, 200};
			}
			void row(Cells const& cells, bool header, bool changed)
			{
				for (int i = 0; i < 3; ++i) widths[i] = std::max(widths[i], 20 + unsigned(cells[i].size()) * 10);
				rows.emplace_back(cells, header, changed);
			}
			void close()
			{
				y += 12;
				for (auto& row : rows)
				{
					unsigned x = 24;
					y += 29;
					for (int i = 0; i < 3; ++i)
					{
						text(x, row.cells[i],
							row.header            ? "#a8becb" :
							row.changed && i == 2 ? "#89efc5" :
													"#ebf1f5",
							15);
						x += widths[i];
					}
					width = std::max(width, x + 24);
					out += std::format(R"(<path d="M24 {}H{}" stroke="#344045"/>)", y + 7, x);
				}
				y += 12;
			}
			std::string finish()
			{
				return std::format(
					R"(<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{1}" viewBox="0 0 {0} {1}" font-family="monospace"><title>Forma</title><rect width="100%" height="100%" fill="#101416"/>{2}</svg>)",
					width, y, out);
			}
		};

		std::string draw(std::vector<Sheet> const& sheets, auto view)
		{
			for (auto& sheet : sheets)
			{
				auto& plan = sheet.data;
				view.start();
				view.line(!plan.item.empty() ? plan.item : sheet.origin.empty() ? "Forma" : sheet.origin, 1);
				if (plan.saved) view.line(std::format("Group {} · revision {}", plan.saved->id, plan.saved->revision));
				if (sheet.source) view.line("Source configuration");
				else
					view.line(std::to_string(plan.cost) + " Forma" +
							  (plan.status == FormaPlan::Status::feasible ? " · feasible, optimum not proven" : ""));
				for (auto& w : plan.warnings) view.line(w);
				for (auto& op : plan.operations)
					if (!op.swap_with.empty()) view.line("Swap " + op.slot + " with " + op.swap_with);
					else view.line("Polarize " + op.slot + ": " + op.polarity);
				view.table();
				view.row({"Slot", sheet.source ? "Polarity" : "Before", sheet.source ? "" : "Planned"}, true, false);
				for (auto& slot : plan.slots)
					view.row({slot.id, slot.before.empty() ? "Unknown" : slot.before, sheet.source ? "" : slot.after},
						false, !slot.before.empty() && slot.before != slot.after);
				view.close();
				for (auto& fit : plan.builds)
				{
					view.line(fit.title.empty() ? fit.member : fit.title, 2);
					if (fit.capacity) view.line(std::format("{} / {} capacity", fit.used, fit.capacity));
					view.table();
					view.row({"Slot", "Mod", "Polarity"}, true, false);
					for (auto& slot : plan.slots)
					{
						auto mod = std::ranges::find(fit.assignments, slot.id, &FormaPlan::Assignment::slot);
						std::string label = "Empty";
						if (mod != fit.assignments.end())
						{
							label = mod->name.empty() ? "Mod" : ranked(*mod);
							if (!mod->source.empty() && mod->source != slot.id) label += " (from " + mod->source + ")";
						}
						view.row(
							{slot.id, label, slot.after}, false, !slot.before.empty() && slot.before != slot.after);
					}
					for (auto& mod : fit.assignments)
						if (mod.slot.empty()) view.row({"Unplaced", ranked(mod), mod.polarity}, false, false);
					view.close();
					for (auto& a : fit.arcanes) view.line("Arcane: " + ranked(a));
					for (auto& a : fit.ability_override) view.line("Ability: " + a);
				}
				view.end();
			}
			return view.finish();
		}
	} // namespace

	std::string render(std::vector<Sheet> const& sheets, bool svg)
	{
		return svg ? draw(sheets, Svg{}) : draw(sheets, Html{});
	}
} // namespace retinue::cli::forma
