module;
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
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
#include <xkbcommon/xkbcommon-keysyms.h>

module retinue.wfgui.app;
import retinue.launch;

namespace retinue::wfgui
{
	Result<Resources> Resources::open()
	{
		auto const& exe = session::installed_executable();
		if (!exe) return std::unexpected(exe.error());
		auto root = std::filesystem::path(*exe).parent_path().parent_path() / "share/retinue";
		Resources result;
		auto faces = std::make_shared<std::vector<std::vector<paint::Face>>>();
		for (auto name : {"Roboto-Regular.ttf", "Roboto-Medium.ttf"})
		{
			auto font = paint::Face::open((root / "fonts" / name).c_str());
			if (!font) return std::unexpected(font.error());
			faces->push_back({std::move(*font)});
		}
		result.fonts = faces;
		auto icons = session::load_icons(root, "wfgui/icons.txt");
		if (!icons) return std::unexpected(icons.error());
		if (!icons->contains("ui/mastery_rank")) return fail(Errc::io, "missing rank placeholder");
		result.icons = std::move(*icons);
		return result;
	}

	void Workbench::select(Page page)
	{
		navigate([=](Navigation& n) { n.select(page); });
		if (page == Page::settings && navigation->layer() == Layer::none) refresh_storage();
	}
	paint::Extent Workbench::minimum_size() const
	{
		auto zoom = scale();
		auto scaled = [zoom](int logical)
		{
			return (logical * int(zoom) + 99) / 100;
		};
		return {std::max(800, scaled(Screen::canvas.width)), std::max(540, scaled(Screen::canvas.height))};
	}
	wayland::ResizeBorder Workbench::resize_border() const
	{
		if (navigation->layer() != Layer::none || navigation->drawer()) return {};
		return {std::round(5 * screen->scale), std::round(10 * screen->scale)};
	}
	unsigned Workbench::displayed_scale() const
	{
		return unsigned(std::lround(screen->scale * 100));
	}
	std::string Workbench::scale_help() const
	{
		if (displayed_scale() == scale()) return "Reset zoom";
		return "Zoom limited by window size. Preferred: " + std::to_string(scale()) + "%. Reset zoom";
	}
	void Workbench::resize(paint::Extent size, double density, bool maximized)
	{
		if (size.width <= 0 || size.height <= 0) return;
		auto fit = std::min(
			{scale() / 100., double(size.width) / Screen::canvas.width, double(size.height) / Screen::canvas.height});
		if (screen.set({double(size.width), double(size.height), fit, density, maximized}))
			navigate(
				[=](Navigation& n)
				{
					if (n.layer() == Layer::menu) n.escape();
					n.resize(float(size.width / fit));
				});
	}
	void Workbench::scale_to(unsigned percent)
	{
		prefs.scale(std::clamp(percent, 75u, 200u), Time::clock::now());
		if (!scale.set(prefs.scale())) return;
		auto s = screen();
		if (surface) surface->minimum_size(minimum_size());
		auto size = surface ? surface->configured_extent() : paint::Extent{int(s.width), int(s.height)};
		resize(size, s.density, s.maximized);
	}
	void Workbench::zoom_out()
	{
		// The first step must also take effect when a tiled window limits zoom.
		auto applied = displayed_scale();
		scale_to(applied < scale() && applied > 75 ? (applied - 1) / 5 * 5 : scale() - 5);
	}
	void Workbench::popup(Menu::Subject subject, ui::Rect anchor)
	{
		// ViewTree::activate already converted the accepted hit to layout units.
		menu.set(Menu{std::move(subject), anchor});
		navigate([](Navigation& n) { n.present(Layer::menu); });
	}
	void Workbench::retire_menu()
	{
		menu_target.reset();
		accepted_choice.reset();
		auto& subject = menu()->subject;
		if (auto sort = std::get_if<SortChoice>(&subject)) collection(sort->page).sortFocus.set({});
		else if (auto sheet = std::get_if<FilterSheet>(&subject)) collection(sheet->page).filterFocus.set(0);
		else if (std::holds_alternative<AlertChoice>(subject)) alertFocus.set({});
		menu.set({});
	}
	std::optional<unsigned> Workbench::menu_cursor() const
	{
		auto& subject = menu()->subject;
		if (auto sort = std::get_if<SortChoice>(&subject))
		{
			auto cursor = collections[unsigned(sort->page)].sortFocus();
			if (cursor) return unsigned(*cursor);
		}
		else if (auto sheet = std::get_if<FilterSheet>(&subject))
		{
			auto cursor = collections[unsigned(sheet->page)].filterFocus();
			if (cursor) return cursor;
		}
		else if (std::holds_alternative<AlertChoice>(subject)) return alertFocus();
		return {};
	}
	void Workbench::dismiss_menu()
	{
		if (!menu()) return;
		// Only a user dismissal returns focus. Navigation, blur and owner
		// replacement retire the popup without requesting its old control.
		auto& subject = menu()->subject;
		if (auto sort = std::get_if<SortChoice>(&subject)) collection(sort->page).sortButton.set(true);
		else if (auto sheet = std::get_if<FilterSheet>(&subject)) collection(sheet->page).filterButton.set(true);
		else if (auto alert = std::get_if<AlertChoice>(&subject))
			alertButton.set(AlertInvoker{alert->field, alert->row});
		navigate([](Navigation& n) { n.escape(); });
	}
	void Workbench::drops(Family family, std::optional<ItemTarget> target, bool owned_only)
	{
		auto& m = collection(Page::relics);
		m.edit(
			[&](Filter& f)
			{
				f = Filter{};
				if (owned_only) f.options[unsigned(Facet::owned)] = true;
				f.category = unsigned(family);
			});
		navigate([&](Navigation& n) { n.relics(family, std::move(target)); });
	}
	void Workbench::select_family(Family family)
	{
		collection(Page::relics).edit([&](Filter& f) { f.category = unsigned(family); });
		navigate([&](Navigation& n) { n.relics(family, n.reward()); });
	}
	void Workbench::toggle_favorite(std::string id)
	{
		prefs.toggle(std::move(id), Time::clock::now());
		favorite_revision.set(++favorites);
	}
	bool Workbench::favorite(std::string_view id) const
	{
		(void)favorite_revision();
		return prefs.favorite(id);
	}
	void Workbench::refresh()
	{
		desktop.refresh();
		planner.refresh();
		if (artwork) artwork->refresh();
		banner.set("");
	}
	void Workbench::refresh_storage()
	{
		layer_bytes.set(surface ? surface->layer_bytes() : 0);
		mounted_bytes.set(artwork ? artwork->bytes() : 0);
		desktop.refresh_storage();
	}
	void Workbench::review_cleanup(std::shared_ptr<service::ArtworkUsage const> const& usage)
	{
		if (navigation->page() != Page::settings || navigation->layer() != Layer::none || !usage || !usage->files)
			return;
		auto& row = usage == thumbnails->value ? thumbnails() : storage();
		if (row.loading || usage != row.value) return;
		cleanup.set(usage);
		navigate([](Navigation& n) { n.present(Layer::modal); });
	}
	void Workbench::confirm_cleanup()
	{
		if (!cleanup() || navigation->layer() != Layer::modal) return;
		if (auto ok = desktop.clear_artwork(cleanup()); !ok) banner.set(std::string(ok.error().operation));
		else
		{
			storage.set(desktop.data().storage);
			thumbnails.set(desktop.data().thumbnails);
		}
		navigate([](Navigation& n) { n.escape(); });
	}
	void Workbench::clear_layers()
	{
		if (surface) surface->clear_layers();
		layer_bytes.set(0);
	}
	Interests Workbench::demand() const
	{
		auto next = navigation->interests();
		if (next.relic_family) next.squad_size = squad_size();
		if (navigation->page() == Page::mastery) next.appraisal = service::AppraisalScope::mastery;
		if (navigation->page() == Page::inventory)
		{
			auto tab = collections[unsigned(Page::inventory)].filter->category;
			next.appraisal = ranked_tab(tab) ? service::AppraisalScope::upgrades :
			                 tab == 5        ? service::AppraisalScope::sets :
			                                   service::AppraisalScope::stacks;
			next.arcanes = tab == 3;
		}
		if (next.market)
		{
			next.market->query = lookup.term();
			next.market->submitted = lookup.submission;
			next.market->refresh = book_refresh;
			if (next.market->book) next.market->book->variant = variant();
		}
		return next;
	}
	void Workbench::publish(DesktopState const& state)
	{
		offline.set(std::string(state.disconnected));
		if (cleanup() && cleanup() != state.storage.value && cleanup() != state.thumbnails.value)
			navigate([](Navigation& n) { n.escape(); });
		auto local_changed = thumbnails.set(state.thumbnails);
		if ((storage.set(state.storage) || local_changed) && navigation->page() == Page::settings)
		{
			if (surface) layer_bytes.set(surface->layer_bytes());
			if (artwork) mounted_bytes.set(artwork->bytes());
		}
		arsenal.set(state.arsenal);
		if (menu())
		{
			auto sort = std::get_if<SortChoice>(&menu()->subject);
			auto sheet = std::get_if<FilterSheet>(&menu()->subject);
			if ((sort && collection(sort->page).filter->category != sort->category) ||
				(sheet && collection(sheet->page).filter->category != sheet->category))
				navigate([](Navigation& n) { n.escape(); });
		}
		upgrades.set(state.upgrades);
		appraisals.set(state.appraisals);
		mastery.set(state.mastery);
		pending_prices.set(state.pending_prices);
		relics.set(state.relics);
		calendar.set(state.calendar);
		fissures.set(state.fissures);
		policy.set(state.notifications);
		policy_busy.set(state.notification_pending);
		reconcile_rules(state);
		auto& owner = account->value;
		bool changed_owner = owner && (!state.account.value || owner->account != state.account.value->account);
		if (changed_owner)
		{
			password.set("");
			draft.set({});
			validation.set("");
			// A disconnected desk may still need to reconcile an interrupted post.
			if (state.disconnected.empty()) post.submitted.reset();
			post.reset(lot_size());
			if ((navigation->layer() == Layer::modal && !cleanup()) ||
				(menu() && std::holds_alternative<OrderMenuState>(menu()->subject)))
				navigate([](Navigation& n) { n.escape(); });
		}
		account.set(state.account);
		post.reconcile(state);
		order_items.set(state.order_items);
		orders.publish(state);
		presence.set(state.presence);
		groups.set(state.groups);
		book_item.set(state.book_item);
		if (book.set(state.book) || changed_owner)
		{
			auto& sale = state.book.value;
			post.suggest(sale ? sale->book.get() : nullptr, book_side(), lot_size());
		}
		lookup.publish(state.matches);
		auto issue = std::string(state.account_error);
		if (issue.empty() && state.order && state.order->state == service::EffectState::rejected)
			issue = "Order change rejected. Check the current order.";
		market_error.set(std::move(issue));
		continue_orders(state);
		market_busy.set(state.account_pending || state.account.loading || orders.sequence.has_value());
		if (!state.notification_error.empty()) banner.set(std::string(state.notification_error));
		if (!prefs.error().empty()) banner.set(std::string(prefs.error()));
		auto page = navigation->page();
		for (unsigned i = 0; i < collections.size(); ++i)
		{
			if (i == unsigned(page))
			{
				auto before = collections[i].catalog();
				collections[i].publish(page, state, prefs,
					page == Page::relics  ? navigation->reward() :
					page == Page::foundry ? navigation->material() :
											std::nullopt,
					favorites);
				auto& current = collections[i].catalog();
				if ((page == Page::foundry || page == Page::mastery) && menu() && before != current && current)
					reconcile_item(*current);
			}
			else if (collections[i].catalog()) collections[i].unmount();
		}
	}
	ui::ImageResource Workbench::image(std::string const& image, std::optional<service::ImageSource> source) const
	{
		if (!artwork || image.empty()) return {};
		auto provider =
			source.value_or(image.contains('/') ? service::ImageSource::wf_market : service::ImageSource::wf_catalog);
		return artwork->resource(provider, image);
	}

	BuildSearch* Workbench::build_search()
	{
		if (planner.draft()) return nullptr;
		if (planner.tab() == PlannerTab::equipment)
			return planner.equipment.item->id.empty() ? &equipment_search : nullptr;
		if (planner.tab() != PlannerTab::discover || planner.preview()) return nullptr;
		if (planner.picking_item()) return &discover_search;
		if (planner.all_equipment() && !planner.profile->account) return nullptr;
		return &title_search;
	}

	void Workbench::receive(session::Event const& event, ui::Interaction const& input, bool handled)
	{
		// A FocusState request can be ahead of the accepted focus while a
		// row is being revealed. The opening activation still owns its invoker.
		if (menu() && input.focus() && menu_target != input.focus()->target)
		{
			accepted_choice = !menu_target && handled ? std::nullopt : menu_cursor();
			menu_target = input.focus()->target;
		}
		if (!handled && capture_keyboard())
		{
			if (auto key = std::get_if<session::Key>(&event); key && key->pressed)
			{
				auto& subject = menu()->subject;
				if (std::holds_alternative<OrderMenuState>(subject)) return order_key(*key);
				if (std::holds_alternative<ItemActions>(subject)) return item_key(*key);
				using enum session::Key::Code;
				if ((key->code == enter || key->code == space) &&
					(!input.focus() || !accepted_choice || accepted_choice != menu_cursor() || key->repeat ||
						key->shift || key->control || key->alt))
					return;
				if (std::holds_alternative<AlertChoice>(subject)) return alert_key(*key);
				if (std::holds_alternative<SortChoice>(subject)) return sort_key(*key);
				return filter_key(*key);
			}
			if (auto focus = std::get_if<session::KeyboardFocus>(&event); focus && !focus->active)
				navigate([](Navigation& n) { n.escape(); });
		}
		if (handled) return;
		if (auto key = std::get_if<session::Key>(&event); key && key->pressed)
		{
			using enum session::Key::Code;
			if (key->code == escape)
			{
				if (!lookup.term().empty()) lookup.dismiss();
				else if (navigation->layer() != Layer::none || navigation->drawer())
					navigate([](Navigation& n) { n.escape(); });
				else if (lookup.editing()) lookup.editing.set(false);
				else if (navigation->page() == Page::market) orders.editing.set(false);
				else if (navigation->page() == Page::builds)
				{
					auto search = build_search();
					if (search && search->editing()) search->editing.set(false);
					else planner.back();
				}
				else if (auto page = navigation->page(); page <= Page::relics)
				{
					auto& m = collection(page);
					m.editing.set(false);
				}
			}
			else if (navigation->layer() == Layer::none)
			{
				if (!key->repeat && (key->symbol == XKB_KEY_F5 || (key->control && key->symbol == XKB_KEY_r)))
					refresh();
				if (key->control && key->symbol == XKB_KEY_f)
				{
					if (navigation->page() <= Page::relics && !navigation->drawer() && !lookup.editing())
					{
						collection(navigation->page()).find();
					}
					else if (navigation->page() == Page::builds && !navigation->drawer() && !lookup.editing())
					{
						if (auto search = build_search())
						{
							if (search == &title_search) planner.discover.content.set(0);
							search->editor.select_all();
							search->editing.set(true);
						}
					}
					else if (navigation->page() == Page::market && !navigation->drawer() && account->value &&
							 !account->value->account.empty() && !lookup.editing())
					{
						orders.editing.set(true);
					}
					else
					{
						navigate([](Navigation& n) { n.show(Rail::market); });
						lookup.find();
					}
				}
				if (key->control && (key->symbol == XKB_KEY_plus || key->symbol == XKB_KEY_equal))
					scale_to(scale() + 5);
				if (key->control && key->symbol == XKB_KEY_minus) zoom_out();
				if (key->control && key->symbol == XKB_KEY_0) scale_to(100);
			}
		}
		auto* pointer = std::get_if<session::Pointer>(&event);
		if (!surface || !pointer || pointer->phase != session::Pointer::Phase::press ||
			pointer->button != ui::PointerButton::primary)
			return;
		auto [x, y] = pointer->position;
		if (x >= 0 && x < screen->width && y >= 0 && y < 40 * screen->scale) surface->begin_move(*pointer);
	}
} // namespace retinue::wfgui
