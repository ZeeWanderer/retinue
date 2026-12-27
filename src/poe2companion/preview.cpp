module;
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <vector>
#include <cstdint>
#include <filesystem>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

module retinue.poe2.companion.host;
import retinue.preview;

namespace retinue::poe2::companion
{
	namespace
	{
		trade::Item example_gear(bool gem)
		{
			trade::Item item;
			item.rarity = gem ? "Gem" : "Rare";
			item.category = gem ? "gem.activegem" : "weapon.bow";
			item.base = gem ? "Tame Beast" : "Short Bow";
			item.base_required = item.automatic = gem;
			item.conditions = {"Modifiable"};
			auto field = [&](auto& lines, std::string text, unsigned begin, unsigned end, unsigned kind, std::string id,
							 trade::Bounds bounds, bool selected = false)
			{
				auto& prop = lines.emplace_back(std::move(text));
				prop.values.emplace_back(begin, end, kind);
				prop.modifier = item.modifiers.size();
				auto& row = item.modifiers.emplace_back();
				row.text = prop.text;
				row.section = "property";
				row.id = "property." + id;
				row.resolution = "resolved";
				row.all_mods = bounds;
				row.selected = selected;
			};
			if (gem)
			{
				field(item.requirements, "Level: 52", 7, 9, 0, "lvl", {{}, 52});
				field(item.requirements, "92 Dex", 0, 2, 0, "dex", {92, {}});
				field(item.properties, "Level: 13", 7, 9, 0, "gem_level", {13, {}}, true);
				field(item.properties, "Sockets: 2", 9, 10, 0, "gem_sockets", {2, 2}, true);
			}
			else
			{
				item.name = "Dusk Flight";
				item.level = 80;
				field(item.properties, "Quality: +10%", 9, 13, 0, "quality", {10, {}});
				field(item.properties, "DPS: 319.5", 5, 10, 1, "dps", {319.5, {}});
				field(item.properties, "Physical DPS: 244.5", 14, 19, 1, "pdps", {244.5, {}});
				field(item.properties, "Elemental DPS: 75", 15, 17, 1, "edps", {75, {}});
				field(item.properties, "Attacks per Second: 1.5", 20, 23, 0, "aps", {1.5, {}});
				field(item.properties, "Critical Hit Chance: 6.5%", 21, 25, 0, "crit", {6.5, {}});
			}
			return item;
		}

		trade::Item armour(bool listing, bool advanced = false)
		{
			trade::Item item;
			item.rarity = "Rare";
			item.name = listing ? "" : "Sorrow Shroud";
			item.base = listing ? "Sacrificial Regalia" : "Runeforged Explorer Armour";
			item.category = "armour.chest";
			item.profile = "nonunique";
			item.offer_exact = !listing;
			item.level = listing ? 82 : 38;
			item.conditions = {"Modifiable"};
			auto mod = [&](std::string text, std::string group = "explicit") -> trade::Modifier&
			{
				auto& row = item.modifiers.emplace_back();
				row.text = std::move(text);
				row.section = group;
				row.id = std::to_string(item.modifiers.size());
				row.resolution = "resolved";
				return row;
			};
			auto property = [&](std::string label, int value)
			{
				auto& prop = item.properties.emplace_back(label + ": " + (label == "Quality" ? "+" : "") +
														  std::to_string(value) + (label == "Quality" ? "%" : ""));
				prop.values.emplace_back(label.size() + 2, prop.text.size(), 1);
				prop.modifier = item.modifiers.size();
				mod(label, "property").all_mods.min = value;
			};
			if (listing)
			{
				item.requirements = {{"Level: 65", {{7, 9, 0}}}, {"72 Str", {{0, 2, 0}}}, {"72 Dex", {{0, 2, 0}}},
					{"72 Int", {{0, 2, 0}}}};
				property("Armour", 273);
				property("Evasion Rating", 392);
				property("Energy Shield", 119);
				mod("+1 to Level of all Corrupted Skill Gems", "implicit");
				for (auto text : {"+144 to Evasion Rating", "+41 to maximum Energy Shield",
						 "9.6 Life Regeneration per second", "74 to 113 Physical Thorns damage", "+60 to maximum Life",
						 "+3 to Strength", "+12% to Lightning Resistance"})
					mod(text);
			}
			else
			{
				mod("45% increased Armour and Evasion").merged_into = {"property.ar", "property.ev"};
				mod("+59 to Armour").all_mods.min = 59;
				mod("+55 to Evasion Rating").all_mods.min = 55;
				mod("+39 to Spirit").all_mods.min = 39;
				mod("10.9 Life Regeneration per second").all_mods.min = 10.9;
				mod("+21% to Lightning Resistance", "desecrated").all_mods.min = 21;
				mod("+6 to Strength").all_mods.min = 6;
				item.modifiers[0].all_mods.min = 45;
				if (advanced)
				{
					for (unsigned i = 0; i < 7; ++i)
					{
						auto& row = item.modifiers[i];
						row.affix = i < 4 ? "Prefix" : "Suffix";
						row.tier = std::array{6, 6, 6, 6, 6, 5, 8}[i];
					}
					item.modifiers[5].explicit_id = "explicit.stat_1671376347";
					item.modifiers[5].rolls.push_back({21, 21, 25});
					item.modifiers[5].merged_into = {"pseudo.pseudo_total_elemental_resistance"};
					item.modifiers[6].merged_into = {"pseudo.pseudo_total_attributes"};
				}
				else item.modifiers[5].section = "explicit";
				property("Quality", 20);
				property("Armour", 362);
				property("Evasion Rating", 325);
				property("Runic Ward", 89);
				if (advanced)
				{
					mod("+6 total to Attributes", "pseudo").all_mods.min = 6;
					auto& resistance = mod("+21% total Elemental Resistance", "pseudo");
					resistance.all_mods.min = 21;
					resistance.selected = true;
					mod("6 Modifiers", "pseudo").all_mods.min = 6;
				}
				auto i = unsigned(item.modifiers.size());
				item.requirements = {
					{"Level: 33", {{7, 9, 0}}, i}, {"31 Str", {{0, 2, 0}}, i + 1}, {"31 Dex", {{0, 2, 0}}, i + 2}};
				mod("Level: 33", "property").all_mods.max = 33;
				mod("31 Str", "property").all_mods.min = 31;
				mod("31 Dex", "property").all_mods.min = 31;
			}
			return item;
		}
	} // namespace
	Status preview(std::string_view name, std::filesystem::path const& output)
	{
		auto indexed = [](unsigned n)
		{
			using namespace std::chrono;
			auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch());
			return (now - std::array{minutes{2}, minutes{20}, minutes{1440}}[n % 3]).count();
		};
		auto size = std::getenv("POE2COMPANION_PREVIEW_SIZE");
		auto extent = retinue::preview::dimensions(size ? size : "900x800", nullptr);
		if (!extent) return std::unexpected(extent.error());
		auto [width, height] = *extent;
		auto art = open_art();
		if (!art) return std::unexpected(art.error());
		Workspace workspace;
		if (auto* setting = std::getenv("POE2COMPANION_PREVIEW_SCALE"))
		{
			auto end = setting + std::string_view(setting).size();
			auto& scale = workspace.settings.scale;
			auto [ptr, error] = std::from_chars(setting, end, scale);
			if (error != std::errc{} || ptr != end || !(scale >= .5 && scale <= 3))
				return fail(Errc::invalid, "invalid preview scale");
		}
		Panels panels(std::move(workspace));
		bool known = panels.model.update(
			[&](Model& m)
			{
				auto fit = overlay_scale(width, height, m.files.settings.scale);
				ui::Size canvas{width / fit, height / fit};
				if (name == "hud")
				{
					panels.banner.set({.corner = true, .line = {}, .experience = "1.88M XP/h   Level in 13m"});
				}
				else if (name.starts_with("tip-"))
				{
					constexpr std::array hints{"tip-evaluate", "tip-inspect", "tip-market", "tip-price", "tip-dps"};
					for (unsigned i = 0; i < hints.size(); ++i)
						if (hints[i] == name) m.tutorial.active = Tip(i);
					if (!m.tutorial.active) return false;
				}
				else if (name == "item-miss")
				{
					m.shortcut(Shortcut::evaluate);
					m.copied({});
				}
				else if (name == "session" || name == "session-areas" || name == "session-afk" ||
						 name == "session-mini" || name == "session-afk-mini" || name == "session-afk-trades" ||
						 name == "session-mini-areas" || name == "session-mini-trades" ||
						 name == "session-mini-closing")
				{
					service::ExileProgress progress;
					progress.session = {3812000, 1980000, 8200, 1};
					progress.current.emplace(
						service::ExileProgress::Visit{{"The Dreadnought", false, 8}, {82000, 30000, 750, 0}});
					progress.recent = {{{"The Ardura Caravan", true, 2}, {90000, 0, -550, 0}},
						{{"The Spires of Deshar", false, 4}, {321000, 155000, 2300, 1}}};
					progress.completed = 7;
					progress.town_ms = 250000;
					progress.field_ms = 3562000;
					progress.xp_per_hour = 1880000;
					auto& s = m.files.settings;
					service::ExileSession state;
					auto& game = std::get<poe2::state::Snapshot>(state.latest.emplace().reading);
					game.scene = "in_game";
					game.player.emplace().experience = 2100000;
					game.player->gold = 11400;
					game.area = progress.current->area;
					state.progress = std::move(progress);
					auto now = Clock::now();
					HudProjection cycle;
					m.log_state = LogState::listening;
					if (name == "session-areas" || name == "session-afk")
					{
						s.area_log = true;
						m.present({.entries = {Tile{"G2_Dreadnought", 32, 8}}}, now);
					}
					if (name == "session" || name == "session-areas")
					{
						m.open(Panel::settings);
						m.settings_screen(SettingsPage::session);
						if (name == "session-areas") m.recap_page(RecapPage::areas);
						panels.banner.set(cycle.project(m, &game, &state, now, 0));
						panels.recap.set({{1, 1}, std::move(state.progress)});
					}
					else
					{
						using namespace std::chrono_literals;
						s.corner = s.xp = true;
						s.recap = name == "session-afk" ? "full" : "mini";
						s.mini =
							name == "session-mini" || name == "session-mini-areas" || name == "session-mini-trades";
						m.present(
							{.entries = {Offer{"A", "Sapphire Ring", "2 exalted", "Test", "", ""},
								 Offer{"B", "Terror Carving Waystone (Tier 15)", "5 exalted", "Test", "", "buy"}}},
							now);
						m.respond(OfferAction::done, m.offers.front().id);
						m.respond(OfferAction::done, m.offers.front().id);
						if (!s.mini) m.present({.entries = {true}}, now);
						if (name == "session-mini-closing") m.present({.entries = {false}}, now);
						auto hud = cycle.project(m, &game, &state, now, 0);
						if (name == "session-mini-areas" || name == "session-mini-trades" ||
							name == "session-afk-trades")
							hud = cycle.project(m, &game, &state, now + 15s, 15000);
						if (name == "session-mini-trades") hud = cycle.project(m, &game, &state, now + 30s, 30000);
						if (hud.report) m.mount_recap(hud.report->panel);
						panels.banner.set(std::move(hud));
					}
				}
				else if (name == "market" || name == "market-folders" || name == "market-folder" ||
						 name == "market-alerts" || name == "market-search" || name == "market-edit" ||
						 name == "market-links" || name == "market-exchange" || name == "market-lots" ||
						 name == "market-filters" || name == "market-results")
				{
					m.files.settings.league = "Forbidden Rites";
					trade::Draft sample;
					sample.base = "Gold Ring";
					sample.status = "securable";
					sample.sort = "price";
					sample.groups.push_back({"and", {{"+#% to Cold Resistance", {25, {}}, {}}}, {}});
					m.files.market.entries.push_back({"Gloom Finger", "", "", sample, {}});
					sample.groups.front().filters.push_back({"+#% to Fire Resistance", {20, {}}, {}});
					m.files.market.entries.push_back({"Life and resistances", "Endgame gear", "", sample, {}});
					m.files.market.folders.push_back("Endgame gear");
					m.open(Panel::market);
					if (name == "market" || name == "market-edit" || name == "market-links")
					{
						sample.league = m.files.settings.league;
						m.front().trade_view.reset(sample);
					}
					if (name == "market-folders" || name == "market-folder")
					{
						m.files.market.folders.push_back("Jewellery");
						m.files.market.colors["Jewellery"] = "sky-blue";
						m.files.market.parents["Jewellery"] = "Endgame gear";
						m.show_folders();
						if (name == "market-folder") m.edit_folder(2);
					}
					if (name == "market-alerts")
					{
						m.files.settings.alerts = "silent";
						m.interests.remember("first", {"Gold Ring", "sky-blue"});
						m.interests.remember("second", {"Life and resistances", "bright-green"});
					}
					if (name == "market-links") m.share_links();
					if (name == "market-edit") m.edit_search(1);
					if (name == "market-exchange" || name == "market-lots")
					{
						m.toggle_exchange();
						auto& t = m.front().trade_view;
						t.draft.want = {"divine", "chaos"};
						t.draft.stock.min = 5;
						t.draft.ungrouped = false;
						t.options.push_back({"chaos", "Chaos Orb", "currency", {}, false, {}});
						if (name == "market-lots")
						{
							t.search(Clock::now());
							trade::Reply reply;
							reply.revision = t.interest(Interest::search).revision;
							reply.total = 2;
							for (auto account : {"Example", "Another"})
							{
								auto& row = reply.listings.emplace_back();
								row.account = account;
								row.indexed_ms = indexed(0);
								row.whisper = std::string("@") + account + " I'd like your {0} for my {1}";
								row.offers.push_back(
									{"exalted", 95, "divine", 2, 23, "{0} Exalted Orb", "{0} Divine Orb"});
								if (reply.listings.size() == 1)
									row.offers.push_back(
										{"exalted", 3, "chaos", 1, 18, "{0} Exalted Orb", "{0} Chaos Orb"});
							}
							t.deliver(Interest::search, std::move(reply), Clock::now());
						}
					}
					if (name == "market-filters" || name == "market-results")
					{
						m.load_search(1, SearchMode::edit);
						auto& t = m.front().trade_view;
						t.draft.price = {1.5, 100};
						if (name == "market-results")
						{
							t.draft.rarity = "rare";
							t.draft.level.min = 60;
							t.draft.groups = {{"and", {{"explicit.life", {50, {}}, {}}}, {}},
								{"count", {{"explicit.cold", {25, {}}, {}}, {"explicit.fire", {25, {}}, {}}}, {1, {}}}};
							t.stat_info = {{"explicit.life", "+# to maximum Life", "explicit", {}, true, {}},
								{"explicit.cold", "+#% to Cold Resistance", "explicit", {}, true, {}},
								{"explicit.fire", "+#% to Fire Resistance", "explicit", {}, true, {}}};
							t.active_group = 1;
							t.expanded = true;
							auto& results = t.results.emplace();
							results.total = 3;
							for (unsigned i = 0; i < 3; ++i)
							{
								auto& row = results.listings.emplace_back();
								row.item.level = 82;
								row.item.base = sample.base;
								row.amount = 35 + 5 * i;
								row.currency = "exalted";
								row.online = true;
								row.account = std::array{"ExampleOne", "ExampleTwo", "ExampleThree"}[i];
								row.indexed_ms = indexed(i);
								row.stat_ids = {"explicit.life"};
							}
						}
					}
					if (name == "market-search")
					{
						m.new_search();
						auto& t = m.front().trade_view;
						t.needle = "Gold";
						t.picker = Picker::base;
						t.catalog.emplace().choices = {{"Gold Ring", "Gold Ring", "Base", {}, false, {}},
							{"Gold Amulet", "Gold Amulet", "Base", {}, false, {}},
							{"Felt Cap", "Goldrim", "Felt Cap", {}, false, {}}};
					}
				}
				else if (name == "settings" || name == "keyboard" || name == "profiles" || name == "warnings" ||
						 name == "warnings-other")
				{
					m.open(Panel::settings);
					if (name == "keyboard") m.settings_screen(SettingsPage::shortcuts);
					if (name == "profiles")
					{
						m.settings_screen(SettingsPage::profiles);
						m.add_profile();
					}
					if (name == "warnings")
					{
						m.settings_screen(SettingsPage::warnings);
						m.edit_warning(hazards[1].id);
					}
					if (name == "warnings-other")
					{
						m.files.settings.warnings["MapAdditionalMonsterDamage"].minimum = 25;
						m.settings_screen(SettingsPage::warnings);
						m.warning_group(hazard_groups.size());
					}
				}
				else if (name == "presets")
				{
					m.open(Panel::stash);
					m.files.settings.presets = {
						{"Sapphire rings", "Sapphire Ring", 6, true}, {"Maps", "Waystone", 0, true}};
					m.edit_preset(0);
				}
				else if (name == "stash-wheel" || name == "command-wheel")
				{
					auto& s = m.files.settings;
					s.stash_wheel = s.command_wheel = true;
					s.presets = {{"Maps", "Waystone", 0, true}, {"Rings and amulets", "Ring|Amulet", 0, true},
						{"Currency", "Orb", 0, true}, {"Hideout", "/hideout", 0, false}};
					m.begin_wheel(name == "stash-wheel" ? Shortcut::stash : Shortcut::commands, {.5, .5});
					m.steer({name == "stash-wheel" ? 60. : 0., -36}, canvas, true);
				}
				else if (name == "notes" || name == "note-wheel" || name == "note-read" || name == "note-edit" ||
						 name == "note-preview")
				{
					m.files.settings.wheel = true;
					m.files.notes = {{"Campaign route", "A2",
										 {"# Before leaving town", "- Check resistances", "- Replace flasks",
											 "# Next stops", "1. Talk to the caravan", "2. Check the waypoint"}},
						{"Gear", "G", {}}, {"Trading", "T", {}}, {"Waystones", "W", {}}, {"Boss checklist", "B", {}}};
					if (name == "note-wheel")
					{
						m.begin_wheel(Shortcut::notes, {.5, .5});
						m.steer({0, -60}, canvas, true);
					}
					else
					{
						m.open(Panel::notebook);
						if (name == "note-read") m.read_note(0);
						else if (name != "notes") m.edit_note(1);
					}
					if (name == "note-preview") m.update_note(NoteEdit::preview);
				}
				else if (name == "offers" || name == "trade-offers" || name == "trade-stash" ||
						 name == "trade-compact" || name == "trade-details" || name == "trade-whisper" ||
						 name == "trade-window" || name == "trade-replies" || name == "trade-reply-edit" ||
						 name == "trade-history" || name == "trade-history-restart")
				{
					m.log_state = LogState::listening;
					m.files.settings.offers = true;
					m.area_name = "The Riverbank";
					m.files.settings.replies.entries(ReplyGroup::incoming) = {
						"One moment, {trader}.", "Hi {trader}, I'm in {area}.", "{itemname} is still available."};
					auto& w = m.files.settings.inbox;
					w.compact = w.bottom_up = w.pinned = name == "trade-compact";
					m.present({.entries = {Offer{"Stormcaller", "Sapphire Ring", "3 exalted", "Standard", "Maps", "", 7,
											   3, false},
								   Offer{"Nightfall", "Terror Carving Waystone (Tier 15)", "5 exalted", "Standard",
									   "Maps", "", 7, 3, true},
								   Offer{"Elm", "Gold Ring", "1 divine", "Standard", "", "whisper", 0, 0, false}}});
					if (name == "trade-stash")
					{
						m.stash_open = true;
						m.offers[0].search.type = "Sapphire Ring";
						m.offers[1].search.type = "Waystone";
						m.respond(OfferAction::locate, m.offers[0].id);
					}
					if (name == "trade-details") m.respond(OfferAction::manage, m.offers[1].id);
					if (name == "trade-whisper")
					{
						panels.whisper.active.set(
							ui::HoverState<unsigned>::Active{m.offers[0].id, {66, 134, 60, 24}, {}});
					}
					if (name == "trade-window" || name == "trade-replies" || name == "trade-reply-edit" ||
						name == "trade-history" || name == "trade-history-restart")
					{
						m.manage_offers();
						if (name == "trade-window") m.settings_screen(SettingsPage::window);
						if (name == "trade-replies") m.settings_screen(SettingsPage::replies);
						if (name == "trade-reply-edit")
						{
							m.settings_screen(SettingsPage::replies);
							m.edit_reply(ReplyGroup::incoming, 1);
						}
						if (name == "trade-history" || name == "trade-history-restart")
						{
							m.respond(OfferAction::done, m.offers.front().id);
							if (name == "trade-history-restart")
							{
								m.restarting = true;
								m.restart_result(true);
							}
							m.respond(OfferAction::done, m.offers.front().id);
							m.offer_tab(2);
						}
					}
				}
				else if (name == "exchange" || name == "exchange-loading")
				{
					m.open(Panel::evaluate);
					auto& t = m.front().trade_view;
					t.inspect("currency", true, {});
					trade::Reply currency;
					currency.revision = t.interest(Interest::item).revision;
					currency.league = "Standard";
					auto& item = currency.item.emplace();
					item.base = "Divine Orb";
					item.instrument = "divine";
					item.rarity = "Currency";
					auto& stock = item.modifiers.emplace_back();
					stock.id = "property.stock";
					stock.value = 5;
					t.deliver(Interest::item, std::move(currency), Clock::now());
					if (name == "exchange")
					{
						trade::Reply quote;
						quote.revision = t.interest(Interest::prices).revision;
						auto& price = quote.prices.emplace_back();
						price.currency = "exalted";
						price.value = 48;
						price.timestamps = {1, 2, 3, 4, 5};
						price.history = {25, 34, 29, 37, 48};
						t.deliver(Interest::prices, std::move(quote), Clock::now());
					}
					t.expanded = true;
					auto& table = t.results.emplace();
					table.total = 2;
					for (unsigned n = 0; n < 2; ++n)
					{
						auto& row = table.listings.emplace_back();
						row.account = n ? "Another" : "Example";
						row.indexed_ms = indexed(0);
						row.online = true;
						row.offers.push_back({"exalted", n ? 48. : 95., "divine", n ? 1. : 2., n ? 8u : 12u, {}, {}});
					}
					t.book.load(table, t.draft, true);
				}
				else if (name == "reading" || name == "inspect-reading")
				{
					m.shortcut(name == "reading" ? Shortcut::evaluate : Shortcut::inspect);
				}
				else if (name == "unique-choices" || name == "unique-picked")
				{
					m.open(Panel::evaluate);
					auto& t = m.front().trade_view;
					auto& item = t.item.emplace();
					item.base = "Gold Ring";
					item.rarity = "Unique";
					item.base_required = true;
					item.level = 82;
					item.variants = {"Andvarius", "Perandus Seal", "Ventor's Gamble"};
					item.profile = "unique";
					t.preset(Profile::exact);
					t.draft.league = "Forbidden Rites";
					t.draft.conditions = item.conditions = {"Unidentified", "Not Cultivated Vaal Unique", "Modifiable"};
					t.draft.level.min = item.level;
					if (name == "unique-picked") m.choose_variant(1);
				}
				else if (name == "waystone" || name == "waystone-edit")
				{
					m.open(Panel::inspect);
					auto& item = m.front().trade_view.item.emplace();
					item.name = "Desolate Route";
					item.rarity = "Rare";
					item.category = "map.waystone";
					item.base = "Waystone (Tier 14)";
					item.level = 80;
					item.ranking = "ready";
					item.properties = {{"Revives Available: 2", {{19, 20, 1}}}, {"Pack Size: +34%", {{11, 15, 1}}}};
					auto add = [&](unsigned group, std::string text, std::string family) -> trade::Modifier&
					{
						auto& row = item.modifiers.emplace_back();
						row.group = group;
						row.text = std::move(text);
						row.warning = std::move(family);
						row.section = "explicit";
						return row;
					};
					auto& damage = add(1, "20(20-24)% increased Monster Damage", "MapMonsterDamageIncrease");
					damage.tier = 1;
					damage.warning_roll = 20;
					m.files.settings.warnings[damage.warning].minimum = 20;
					add(2, "22% more Monster Life", "MapMonsterLifeIncrease").warning_roll = 22;
					add(3, "Monsters have 71(70-79)% increased Ailment Threshold", "MapMonsterStunAilmentThreshold");
					add(3, "Monsters have 72(70-79)% increased Stun Threshold", "MapMonsterStunAilmentThreshold");
					add(4, "Unrecognized area modifier", {});
					if (name == "waystone-edit") m.inspect_warning(0);
				}
				else if (name == "market-saved-item")
				{
					m.open(Panel::evaluate);
					auto& original = m.primary.trade_view.item.emplace();
					original.name = "Gloom Finger";
					original.base = "Gold Ring";
					original.rarity = "Rare";
					original.level = 82;
					m.primary.trade_view.draft.league = "Standard";
					trade::Draft saved;
					saved.copied_item = "fixture";
					saved.level.min = 64;
					m.files.market.entries.emplace_back("Weapon", "", "", saved, std::nullopt);
					m.saved_searches();
					m.load_search(0, SearchMode::edit);
					auto& t = m.market.trade_view;
					trade::Reply result;
					result.revision = t.interest(Interest::item).revision;
					result.item = example_gear(false);
					t.deliver(Interest::item, std::move(result), Clock::now());
				}
				else if (name == "weapon" || name == "gem-auto" || name == "item-unknown" || name == "catalog-failed")
				{
					m.open(Panel::evaluate);
					auto& t = m.front().trade_view;
					t.inspect("fixture", true, {});
					trade::Reply result;
					result.revision = t.interest(Interest::item).revision;
					result.league = "Forbidden Rites";
					result.item = example_gear(name == "gem-auto");
					if (name == "item-unknown" || name == "catalog-failed")
					{
						result.item->unavailable = "not_in_trade_catalog";
						result.item->prediction_available = false;
						if (name == "catalog-failed") result.status = "catalog_unavailable";
					}
					t.deliver(Interest::item, std::move(result), Clock::now());
				}
				else if (name == "evaluate" || name == "estimate" || name == "estimate-details" || name == "inspect" ||
						 name == "estimate-loading" || name == "estimate-details-loading" || name == "results" ||
						 name == "long-results" || name == "page-failed" || name == "searching" ||
						 name == "listing-preview" || name == "armour" || name == "armour-preview" ||
						 name == "armour-estimate" || name == "armour-advanced" || name == "armour-settings" ||
						 name == "armour-market" || name == "armour-finder" || name == "armour-peers" ||
						 name == "mixed-results")
				{
					m.open(name == "inspect" ? Panel::inspect : Panel::evaluate);
					auto& t = m.front().trade_view;
					t.item.emplace();
					auto& item = *t.item;
					item.name = "Gloom Finger";
					item.base = "Gold Ring";
					item.rarity = "Rare";
					item.level = 82;
					t.draft.league = "Forbidden Rites";
					t.draft.currency = "exalted";
					t.draft.status = "securable";
					t.draft.sort = "price";
					unsigned i{};
					for (auto text : {"+80 to maximum Life", "+35% to Fire Resistance", "+28% to Cold Resistance"})
					{
						auto& row = item.modifiers.emplace_back();
						row.text = text;
						row.id = std::to_string(i++);
						row.fuzzy.min = 20;
						row.resolution = "resolved";
					}
					t.draft.conditions = item.conditions = {"Modifiable"};
					if (name == "estimate" || name == "estimate-details" || name == "estimate-details-loading" ||
						name == "armour-estimate" || name == "armour-advanced" || name == "armour-settings")
					{
						auto& price = t.estimates.emplace_back();
						price.currency = "exalted";
						price.value = 40;
						price.low = 30;
						price.high = 50;
						price.confidence = 75;
						if (name == "estimate-details-loading") t.toggle_estimate();
						if (name == "estimate-details")
						{
							t.expanded_estimate = true;
							price.suggested = {"0", "1"};
							price.lowering = {"2"};
						}
					}
					for (unsigned k = 0; k < item.modifiers.size(); ++k)
					{
						auto& row = item.modifiers[k];
						row.section = "explicit";
						row.all_mods.min = std::array{80., 35., 28.}[k];
						row.fuzzy.min = *row.all_mods.min * .9;
					}

					t.options = {{"exalted", "Exalted Orb Equivalent", "currency", {}, false, {}},
						{"securable", "Instant Buyout", "status", {}, false, {}}};
					if (name == "estimate-loading")
					{
						trade::Reply inspected;
						inspected.item = std::move(t.item);
						inspected.item->prediction_available = true;
						inspected.league = t.draft.league;
						inspected.choices = std::move(t.options);
						t.inspect("ring", true, {});
						inspected.revision = t.interest(Interest::item).revision;
						t.deliver(Interest::item, std::move(inspected), Clock::now());
					}
					if (name == "searching") t.search(Clock::now());
					if (name == "results" || name == "long-results" || name == "page-failed" ||
						name == "listing-preview" || name.starts_with("armour") || name == "mixed-results")
					{
						if (name.starts_with("armour"))
						{
							item = armour(false, name == "armour-advanced");
							t.profile = ProfileId{Profile::quick};
							t.draft.omit_base = true;
							for (unsigned i = 0; i < item.modifiers.size(); ++i)
								if (item.modifiers[i].selected) t.select(i);
						}
						if (name == "listing-preview" || name == "armour-preview") m.front().comparison.set(0);
						if (name == "mixed-results")
						{
							t.draft.currency.clear();
							t.draft.status = "available";
							t.options.push_back({"available", "Available", "status", {}, false, {}});
						}
						auto now = Clock::now();
						t.search(now);
						trade::Reply table;
						table.revision = t.interest(Interest::search).revision;
						table.league = t.draft.league;
						table.total = name == "long-results" ? 25 : 3;
						for (unsigned n = 0; n < table.total; ++n)
						{
							auto& row = table.listings.emplace_back();
							row.account = std::array{"ExampleOne", "ExampleTwo", "ExampleThree"}[n % 3];
							row.indexed_ms = indexed(n);
							row.online = true;
							row.item = item;
							row.item.name.clear();
							row.item.level = std::array{82, 84, 81}[n % 3];
							row.amount = 35 + 5 * n;
							row.currency = "exalted";
							row.whisper = "Example";
							if (name.starts_with("armour"))
							{
								// Match the controlled sellers in the original renderer's compareArmour.
								row.item = armour(true);
								row.account = "ExampleOne";
								row.amount = 35;
								row.method = "secure";
								row.whisper.clear();
							}
							if (name == "mixed-results")
							{
								row.method = n ? "whisper" : "secure";
								row.quality = n == 1 ? 20 : 0;
								if (!n)
								{
									row.amount = 1;
									row.currency = "divine";
									row.whisper.clear();
								}
							}
						}
						if (name == "page-failed")
						{
							table.handle = 1;
							table.next = 3;
							table.total = 12;
						}
						t.deliver(Interest::search, std::move(table), now);
						if (name == "page-failed" && t.visible_rows(3, false, true))
						{
							trade::Reply failure;
							failure.revision = t.interest(Interest::page).revision;
							failure.status = "provider_unavailable";
							t.deliver(Interest::page, std::move(failure), now);
						}
						if (name == "armour-settings") m.shortcut(Shortcut::hud);
						if (name == "armour-market" || name == "armour-finder") m.show_market();
						if (name == "armour-finder") m.new_search();
						if (name == "armour-peers")
						{
							m.files.settings.xp = true;
							panels.position(Panel::settings).set({8, 8});
							m.shortcut(Shortcut::market);
							m.shortcut(Shortcut::hud);
							panels.banner.set({.line = {}, .experience = "1.88M XP/h   Level in 13m"});
						}
						if (name == "mixed-results")
						{
							trade::Reply prices;
							prices.revision = t.interest(Interest::rates).revision;
							prices.league = t.draft.league;
							prices.rates = {{"exalted", 1}, {"divine", 200}};
							t.deliver(Interest::rates, std::move(prices), now);
						}
					}
				}
				else return false;
				return true;
			});
		if (!known) return fail(Errc::invalid, "unknown panel");
		if (name == "market-alerts") panels.alert({{1, 1}, true, false, {{"first", 2}, {"second", 1}}}, Clock::now());
		compute::Executor executor(2);
		return retinue::preview::render(executor, overlay(panels, *art, width, height), (*art)->fonts, *extent, output);
	}
} // namespace retinue::poe2::companion
