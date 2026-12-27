module;
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <yyjson.h>

export module retinue.wfgui.capture;
import retinue.wfgui.app;
import retinue.preview;
import retinue.compute;

namespace retinue::wfgui
{
	using namespace std::chrono_literals;

	export struct CaptureOptions
	{
		std::string target, hover, animation, collapsed, query, selection, listing;
		std::optional<Intent> order;
		std::filesystem::path report;
		std::optional<unsigned> category, from;
		unsigned scroll{}, elapsed{};

		Status validate(Page page, unsigned selected, bool live) const
		{
			auto count = categories(page).size();
			if (!count && (category || from || animation == "search" || animation == "category"))
				return fail(Errc::invalid, "collection preview options require a collection page");
			if (!query.empty() && !count && page != Page::market)
				return fail(Errc::invalid, "search requires a collection or Market");
			if (!selection.empty() && !order && (page != Page::builds || !live))
				return fail(Errc::invalid, "select a Market editor or a live Build Planner tab");
			if (!listing.empty() && (!live || !service::valid_slug(listing) || !collapsed.empty()))
				return fail(Errc::invalid, "a market item needs a live preview, an item slug and open rails");
			if (count && (selected >= count || (from && *from >= count)))
				return fail(Errc::invalid, "category outside this page");
			if (from && animation != "category")
				return fail(Errc::invalid, "--from-category requires --animate category");
			if (animation == "category" && from.value_or(0) == selected)
				return fail(Errc::invalid, "choose two different categories");
			if (animation == "search" && !query.empty())
				return fail(Errc::invalid, "search must start empty to expand");
			auto rails = [](std::string_view name)
			{
				return name.empty() || name == "left" || name == "right" || name == "both";
			};
			if (!rails(collapsed) || (!rails(animation) && animation != "search" && animation != "category"))
				return fail(Errc::invalid, "unknown rail or animation");
			if (elapsed > 10000) return fail(Errc::invalid, "sample time outside 0..10000 ms");
			return {};
		}

		void prepare(Workbench& w, unsigned selected) const
		{
			auto page = w.navigation->page();
			if (page <= Page::relics)
			{
				auto start = animation == "category" ? from.value_or(0) : selected;
				if (page == Page::relics) w.select_family(Family(start));
				w.collection(page).edit(
					[&](Filter& filter)
					{
						filter.category = start;
						filter.search = query;
					});
			}
			w.navigate(
				[&](Navigation& n)
				{
					if ((collapsed == "left" || collapsed == "both") && !n.compact()) n.toggle_left();
					if ((collapsed == "right" || collapsed == "both") && n.visible()) n.toggle_right();
				});
			if (!listing.empty()) w.prices({{}, listing, listing});
		}
	};

	namespace
	{
		using Regions = std::vector<ui::RegionBounds>;

		std::optional<ui::Rect> locate(Regions const& regions, std::string_view target)
		{
			unsigned occurrence{};
			if (auto pos = target.find('#'); pos != target.npos)
			{
				auto end = target.data() + target.size();
				auto r = std::from_chars(target.data() + pos + 1, end, occurrence);
				if (r.ptr != end || r.ec != std::errc{}) return {};
				target = target.substr(0, pos);
			}
			for (auto& region : regions)
			{
				if (region.name != target) continue;
				if (!occurrence) return region.visible;
				--occurrence;
			}
			return {};
		}

		template <class Rows, class Name>
		auto selected_row(Rows const& rows, std::string const& selection, Name name) -> typename Rows::value_type const*
		{
			if (selection.empty()) return rows.empty() ? nullptr : &rows.front();
			for (auto& row : rows)
				if (row.id == selection) return &row;
			typename Rows::value_type const* match = nullptr;
			for (auto& row : rows)
			{
				if (!std::ranges::equal(name(row), selection,
						[](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }))
					continue;
				if (match) return nullptr;
				match = &row;
			}
			return match;
		}

		Status select_build(PlanModel& model, DesktopState const& data, std::string const& key)
		{
			switch (model.tab())
			{
			case PlannerTab::groups:
			{
				auto row = selected_row(data.groups.value->groups, key, [](auto& g) -> auto& { return g.name; });
				if (!row) return fail(Errc::invalid, "missing or ambiguous group; specify its ID");
				model.open(row->id);
				break;
			}
			case PlannerTab::equipment:
			case PlannerTab::discover:
			{
				if (model.tab() == PlannerTab::discover && key.find_first_not_of("0123456789") == key.npos)
				{
					std::uint64_t id{};
					auto end = key.data() + key.size();
					auto result = std::from_chars(key.data(), end, id);
					if (result.ec != std::errc{} || result.ptr != end || !id)
						return fail(Errc::invalid, "expected an Overframe build ID");
					model.inspect(id);
					break;
				}
				auto row = selected_row(data.arsenal.value->items, key, [](auto& item) -> auto& { return item.name; });
				if (!row || row->category.empty())
					return fail(Errc::invalid, "missing or ambiguous equipment; specify its ID");
				model.browse(model.tab(), {row->id, row->name, row->category, row->owned});
				break;
			}
			}
			return {};
		}

		Status prepare_market(Workbench& w, CaptureOptions const& options)
		{
			if (!options.query.empty()) w.orders.query().set(options.query);
			if (!options.order) return {};
			auto& owner = w.account->value;
			if (!owner || owner->account.empty()) return fail(Errc::invalid, "order preview needs a signed-in account");
			auto name = [&](auto& row)
			{
				return order_target(row, w.order_items->value.get()).name;
			};
			auto row = selected_row(owner->orders, options.selection, name);
			if (!row) return fail(Errc::invalid, "missing or ambiguous order; specify its ID");
			w.edit(*row, *options.order, name(*row));
			if (w.navigation->layer() != Layer::modal || w.draft->order.id != row->id)
				return fail(Errc::invalid, "order editor unavailable");
			return {};
		}

		void scroll_page(Workbench& w, double offset)
		{
			auto page = w.navigation->page();
			if (page <= Page::relics) w.collection(page).offset.set(offset);
			else if (page == Page::settings) w.settings_scroll.set(offset);
			else if (page == Page::builds) w.planner.viewport().set(offset);
			else if (w.navigation->layer() == Layer::modal) w.order_edit_scroll.set(offset);
			else if (w.account->value && !w.account->value->account.empty()) w.orders.offset.set(offset);
			else w.account_scroll.set(offset);
		}

		Status report(std::filesystem::path const& output, Workbench& w, Regions const& regions, ui::Rect crop)
		{
			std::unique_ptr<yyjson_mut_doc, decltype(&yyjson_mut_doc_free)> doc(
				yyjson_mut_doc_new(nullptr), yyjson_mut_doc_free);
			auto d = doc.get();
			auto root = yyjson_mut_obj(d);
			if (!root) return fail(Errc::allocation, "preview report");
			yyjson_mut_doc_set_root(d, root);
			auto rect = [&](yyjson_mut_val* parent, char const* key, ui::Rect r)
			{
				auto box = yyjson_mut_obj_add_obj(d, parent, key);
				return box && yyjson_mut_obj_add_real(d, box, "x", r.x) && yyjson_mut_obj_add_real(d, box, "y", r.y) &&
				       yyjson_mut_obj_add_real(d, box, "width", r.width) &&
				       yyjson_mut_obj_add_real(d, box, "height", r.height);
			};
			if (!yyjson_mut_obj_add_real(d, root, "scale", w.screen->scale) || !rect(root, "crop", crop))
				return fail(Errc::allocation, "preview dimensions");
			auto list = yyjson_mut_obj_add_arr(d, root, "regions");
			if (!list) return fail(Errc::allocation, "preview regions");
			std::map<std::string_view, unsigned> seen;
			for (auto& region : regions)
			{
				auto item = yyjson_mut_arr_add_obj(d, list);
				auto key = std::string(region.name) + "#" + std::to_string(seen[region.name]++);
				if (!item || !yyjson_mut_obj_add_strcpy(d, item, "target", key.c_str()) ||
					!rect(item, "bounds", region.bounds) || !rect(item, "visible", region.visible))
					return fail(Errc::allocation, "preview region");
			}
			if (auto page = w.navigation->page(); page <= Page::relics)
			{
				auto& frame = w.collection(page).accepted;
				if (auto items = frame.visibleItems;
					items && (!yyjson_mut_obj_add_uint(d, root, "first", items->first) ||
								 !yyjson_mut_obj_add_uint(d, root, "end", items->end) ||
								 !yyjson_mut_obj_add_real(d, root, "offset", frame.offset)))
					return fail(Errc::allocation, "preview grid");
			}
			std::error_code ec;
			if (output.has_parent_path()) std::filesystem::create_directories(output.parent_path(), ec);
			if (ec || !yyjson_mut_write_file(output.c_str(), d, YYJSON_WRITE_PRETTY, nullptr, nullptr))
				return fail(Errc::io, "write preview report");
			return {};
		}

		Status interact(ui::ViewTree& tree, ui::Placed const& layout, std::string_view target, Time time,
			std::optional<ui::ViewTree::Activation> action = {})
		{
			auto r = locate(layout.inspect(), target);
			if (!r) return fail(Errc::invalid, "preview interaction target is not visible");
			auto pick = layout.pick({r->x + r->width / 2, r->y + r->height / 2});
			if (action)
			{
				if (!pick.control ||
					!tree.activate(pick.control->target.handler.action, pick.control->visible, *action))
					return fail(Errc::invalid, "unavailable preview action");
			}
			else
			{
				std::optional<ui::Action> hover;
				if (pick.control) hover = pick.control->target.handler.action;
				tree.pointer(hover, false, pick.regions, pick.anchor, time);
			}
			return {};
		}

		// Readiness uses the service clock. Rendering uses a separate sample clock:
		// provider latency must not determine which part of a transition is captured.
		Status load(Workbench& w, ui::ViewTree& tree, Time sample, bool planner)
		{
			session::Poll poll;
			auto stop = Time::clock::now() + 30s;
			for (;;)
			{
				auto now = Time::clock::now();
				w.desktop.advance(now, poll, w.demand());
				if (planner) w.planner.advance(w.desktop, now, true);
				auto& data = w.desktop.data();
				w.publish(data);
				auto updated = tree.update(sample);
				if (!updated) return std::unexpected(updated.error());
				if (auto ok = w.artwork->advance(now, data.epoch); !ok) return ok;
				w.desktop.images(w.artwork->take_outcomes(), now);
				if (!data.disconnected.empty()) return fail(Errc::io, "desktop service unavailable");
				auto page = w.navigation->page();
				if (!data.arsenal.value && !data.arsenal.error.empty())
				{
					std::fprintf(stderr, "Arsenal: %s\n", std::string(data.arsenal.error).c_str());
					return fail(Errc::io, "desktop catalog unavailable");
				}
				auto ready = data.arsenal.value && (page != Page::relics || data.relics.value) &&
				             (page != Page::builds || data.groups.value) &&
				             (page != Page::market || data.account.value);
				if (ready && !w.planner.pending() && !data.book.loading && !data.storage.loading &&
					!data.order_items.loading && !data.upgrades.loading && !data.appraisals.loading &&
					!data.mastery.loading && !w.artwork->pending() && !tree.pending() &&
					(!w.demand().activity || (!data.calendar.loading && !data.fissures.loading)))
					return {};
				if (now >= stop)
				{
					if (!ready || w.planner.pending() || data.book.loading)
						return fail(Errc::io, "desktop data timed out");
					std::fputs("Preview deadline reached while loading assets\n", stderr);
					return {};
				}
				poll.clear();
				w.desktop.watch(poll);
				if (planner) w.planner.watch(poll);
				w.artwork->watch(poll);
				if (tree.pending()) continue;
				poll.wake_at(stop);
				if (auto ok = poll.wait(); !ok) return std::unexpected(ok.error());
			}
		}
	} // namespace

	export Status capture(compute::Executor& executor, Workbench& w, paint::Extent extent,
		std::filesystem::path const& path, std::string_view example, CaptureOptions const& options, unsigned category,
		DesktopState const& fixture)
	{
		using Activation = ui::ViewTree::Activation;
		auto tree = w.compose();
		auto now = Time{};
		auto page = w.navigation->page();
		bool planner = page == Page::builds && !options.selection.empty();
		auto settle = [&]
		{
			return load(w, tree, now, planner);
		};
		preview::Sequence frames(executor, w.resources.fonts, extent);
		if (w.artwork)
		{
			if (auto ok = settle(); !ok) return ok;
			if (planner)
			{
				if (auto ok = select_build(w.planner, w.desktop.data(), options.selection); !ok) return ok;
				if (auto ok = settle(); !ok) return ok;
				if (!w.planner.error().empty()) return fail(Errc::io, "could not load selected build");
			}
			if (!options.listing.empty() && !w.book->value) return fail(Errc::io, "could not load market listing");
		}
		if (page == Page::market)
			if (auto ok = prepare_market(w, options); !ok) return ok;
		if (options.scroll) scroll_page(w, options.scroll * w.screen->scale);
		if (auto ok = frames.present(tree, now); !ok) return ok;
		if (w.artwork)
		{
			if (auto ok = settle(); !ok) return ok;
			if (auto ok = frames.present(tree, now); !ok) return ok;
			std::printf("Mounted artwork: %zu bytes\n", w.artwork->bytes());
		}
		auto& base = *frames.accepted();
		auto& animation = options.animation;
		if (example.ends_with(":filters"))
		{
			if (auto ok = interact(tree, base, "page.filter", now, Activation::primary); !ok) return ok;
		}
		else if (example == "foundry:part")
		{
			if (auto ok = interact(tree, base, "page.part", now, Activation::context); !ok) return ok;
		}
		else if (example.ends_with(":menu"))
		{
			if (auto ok = interact(tree, base, "page.item", now, Activation::context); !ok) return ok;
		}
		else if (example == "builds:card")
		{
			if (auto ok = interact(tree, base, "build.slot", now); !ok) return ok;
			if (!w.card()) return fail(Errc::invalid, "preview slot is not interactive");
		}
		else if (example == "settings:confirm")
		{
			if (auto ok = interact(tree, base, "settings.clearImages", now, Activation::primary); !ok) return ok;
		}
		else if (animation == "category")
		{
			auto tab = "page.category#" + std::to_string(category);
			if (auto ok = interact(tree, base, tab, now, Activation::primary); !ok) return ok;
			if (!w.artwork) w.publish(fixture);
		}
		else if (animation == "search")
		{
			w.collection(w.navigation->page()).find();
		}
		else if (!animation.empty())
		{
			if ((animation == "both" || animation == "left") && w.screen->width / w.screen->scale < 720)
				return fail(Errc::invalid, "left rail is fixed at this width");
			w.navigate(
				[&](Navigation& n)
				{
					if (animation != "right") n.toggle_left();
					if (animation != "left") n.toggle_right();
				});
		}
		else if (!options.hover.empty())
		{
			if (auto ok = interact(tree, base, options.hover, now); !ok) return ok;
		}
		if (!example.empty() || !animation.empty() || !options.hover.empty())
		{
			if (auto ok = frames.present(tree, now); !ok) return ok;
			if (w.artwork)
				if (auto ok = settle(); !ok) return ok;
			if (auto ok = frames.present(tree, now + std::chrono::milliseconds(options.elapsed)); !ok) return ok;
		}
		auto crop = ui::Rect{0, 0, double(extent.width), double(extent.height)};
		if (!options.report.empty() || !options.target.empty())
		{
			auto regions = frames.accepted()->inspect();
			if (!options.target.empty() && options.target != "window")
			{
				auto visible = locate(regions, options.target);
				if (!visible) return fail(Errc::invalid, "preview crop target is not visible");
				crop = visible->intersect(crop);
			}
			if (!options.report.empty())
			{
				if (auto ok = report(options.report, w, regions, crop); !ok) return ok;
			}
		}
		return frames.save(path, crop);
	}
} // namespace retinue::wfgui
