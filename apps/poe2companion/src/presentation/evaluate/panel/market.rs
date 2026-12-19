use super::*;
use crate::presentation::evaluate::evaluate_model::{Finder, GroupMode};
use crate::presentation::evaluate::market::{Action, Folder, Market, PAGE};

mod exchange;

pub(super) fn marker(p: &mut Canvas, rect: Rect, color: Option<&String>, s: f32) {
    let rgb: u32 = match color.map(String::as_str) {
        Some("bright-red") => 0xff0000,
        Some("hot-pink") => 0xff00c8,
        Some("vivid-purple") => 0xcc00ff,
        Some("lavender") => 0xb179ff,
        Some("forest-green") => 0x378500,
        Some("bright-green") => 0x4fba2e,
        Some("mint-green") => 0x0dda70,
        Some("pale-green") => 0x63ff8c,
        Some("cyan") => 0x08eaff,
        Some("royal-blue") => 0x2c5fce,
        Some("primary-blue") => 0x0077ff,
        Some("sky-blue") => 0x96b8f3,
        Some("lemon-yellow") => 0xfff600,
        Some("deep-orange") => 0xfe7b00,
        Some("lime-yellow") => 0xe2ff84,
        Some("peach") => 0xffc081,
        _ => return,
    };
    fill(
        p,
        Rect {
            width: px(3, s),
            ..rect
        },
        rgba((rgb >> 16) as u8, (rgb >> 8) as u8, rgb as u8, 255),
    );
}

const ROW: u32 = 28;
const STAT_ROW: u32 = 40;

const ADD_Y: u32 = 178;
const GROUP_Y: u32 = ADD_Y + 38;
const STATS_Y: u32 = GROUP_Y + 36;

impl Menu {
    pub(super) fn label(self, model: &EvaluateModel) -> &str {
        let group = model.finder.as_ref().map(|f| f.groups.current());
        match self {
            Self::TradeLanguage => model.trade_language.label(),
            Self::Profiles => model
                .profile
                .map_or("Choose profile", |id| model.profiles.label(id)),
            Self::GroupMode => group.map_or("", |g| g.mode.name()),
            Self::StatOption(i) => group
                .and_then(|g| g.filters.get(i))
                .and_then(|f| f.option.as_ref())
                .map_or("Select option", |o| o.text.as_str()),
            _ => model.choice_label(self.key()),
        }
    }

    pub(super) fn stat_choices(
        self,
        model: &EvaluateModel,
    ) -> impl Iterator<Item = (Option<&str>, &str)> {
        let group = model.finder.as_ref().map(|f| f.groups.current());
        let options = match self {
            Self::StatOption(i) => group
                .and_then(|g| g.filters.get(i))
                .map(|f| f.stat.options.as_slice())
                .unwrap_or_default(),
            _ => &[],
        };
        let modes = GroupMode::ALL.into_iter().filter(move |&mode| {
            self == Self::GroupMode
                && (mode != GroupMode::Mercenary
                    || (group.is_some_and(|g| g.filters.iter().all(|f| mode.accepts(&f.stat)))
                        && model
                            .catalog()
                            .is_some_and(|c| c.stats.iter().any(|s| mode.accepts(s)))))
        });
        modes.map(|m| (Some(m.name()), m.name())).chain(
            options
                .iter()
                .map(|o| (Some(o.id.as_str()), o.text.as_str())),
        )
    }
}

impl Target {
    pub(super) fn is_market_field(self, model: &EvaluateModel) -> bool {
        let Some(finder) = model.finder.as_ref() else {
            return false;
        };
        if let Some(exchange) = &finder.exchange {
            return finder.catalog.is_some()
                && match self {
                    Target::StockMin | Target::StockMax => exchange.picker.is_none(),
                    Target::ItemName => exchange.picker.is_some(),
                    _ => false,
                };
        }
        if finder.stat_text.is_some() {
            return self == Target::StatName;
        }
        match self {
            Target::ItemName | Target::MinPrice | Target::MaxPrice => finder.catalog.is_some(),
            Target::GroupMin => matches!(
                finder.groups.current().mode,
                GroupMode::Count | GroupMode::Mercenary
            ),
            Target::GroupMax => finder.groups.current().mode == GroupMode::Count,
            Target::StatMin(i) | Target::StatMax(i) => {
                finder
                    .groups
                    .current()
                    .filters
                    .get(i)
                    .is_some_and(|f| f.stat.numeric && !f.disabled)
                    && i / Finder::PAGE == finder.groups.page
            }
            _ => false,
        }
    }
}

pub(super) fn form_height(finder: &Finder) -> f32 {
    if finder.catalog.is_none() {
        36.
    } else if finder.choosing() {
        64. + ROW as f32 * Finder::ROWS as f32
    } else if finder.exchange.is_some() {
        exchange::HEIGHT as f32
    } else if finder.selected().is_some() {
        let count = finder
            .groups
            .current()
            .filters
            .len()
            .saturating_sub(finder.groups.page * Finder::PAGE);
        if finder.groups.count() == 0 {
            (ADD_Y + 32) as f32
        } else {
            STATS_Y as f32 + STAT_ROW as f32 * count.min(Finder::PAGE) as f32
        }
    } else {
        134. + ROW as f32 * finder.row_count() as f32
    }
}

impl PanelArtwork {
    fn seller_group(
        &mut self,
        p: &mut Canvas,
        group: Rect,
        grouped: bool,
        input: &Interaction,
        s: f32,
    ) {
        let target = Target::GroupBySeller;
        self.hits.push(Hit {
            target,
            rect: group,
        });
        let check = Rect {
            x: group.x + px(4, s),
            y: group.y + group.height.saturating_sub(px(14, s)) / 2,
            width: px(14, s),
            height: px(14, s),
        };
        surface(
            p,
            check,
            px(2, s),
            if input.hover == Some(target) {
                INK
            } else {
                ACCENT
            },
            PANEL,
            u(s),
        );
        if grouped {
            fill(p, check.inset(px(3, s)), ACCENT);
        }
        self.label(
            p,
            cell(group, 0.1, 1.),
            "Group by seller",
            13. * s,
            INK,
            true,
        );
    }

    pub fn scroll_suggestions(
        &self,
        input: &mut Interaction,
        finder: &mut Finder,
        index: usize,
        amount: f64,
    ) -> bool {
        let row = index.saturating_sub(finder.first);
        let max = finder.last_start();
        if !Self::wheel_offset(
            &mut input.wheel,
            Target::ItemName,
            &mut finder.first,
            max,
            amount,
        ) {
            return false;
        }
        finder.cursor = finder.first + row.min(Finder::ROWS - 1);
        input.hover = Some(Target::Suggestion(finder.cursor));
        true
    }

    pub(super) fn paint_finder(
        &mut self,
        p: &mut Canvas,
        area: Rect,
        finder: &Finder,
        model: &EvaluateModel,
        input: &Interaction,
        s: f32,
    ) {
        if finder.catalog.is_none() {
            self.label(
                p,
                area,
                if finder.exchange.is_some() {
                    "Exchange"
                } else {
                    "Item search"
                },
                14. * s,
                ACCENT,
                false,
            );
            return;
        }
        if let Some(exchange) = &finder.exchange {
            self.paint_exchange(p, area, finder, exchange, model, input, s);
            return;
        }
        let line = |y, h| Rect {
            y: area.y + px(y, s),
            height: px(h, s),
            ..area
        };
        let top = line(0, 22);
        if let Some(text) = &finder.stat_text {
            self.label(p, top, "Add stat", 13. * s, ACCENT, true);
            self.text_field(
                p,
                line(26, 32),
                Target::StatName,
                text,
                "Search stats",
                true,
                input,
                s,
            );
            let list = line(64, ROW * Finder::ROWS as u32);
            fill(p, list, PANEL);
            if finder.stat_suggestions().next().is_none() {
                self.label(p, list, "No matching stats", 13. * s, MUTED, false);
            }
            for (row, (index, stat)) in finder.stat_suggestions().enumerate() {
                let rect = line(64 + row as u32 * ROW, ROW);
                self.suggestion_row(p, rect, index, finder.cursor, input);
                self.label(
                    p,
                    cell(rect, 0., 0.21),
                    stat.source(),
                    12. * s,
                    ACCENT,
                    true,
                );
                self.label(
                    p,
                    cell(rect, 0.21, 1.),
                    &stat.text.replace('\n', " / "),
                    13. * s,
                    INK,
                    true,
                );
            }
            return;
        }
        if let Some(item) = finder.selected() {
            let kind = if item.name.is_some() {
                item.base.as_str()
            } else {
                "Item base"
            };
            self.label(p, cell(top, 0., 0.49), kind, 13. * s, ACCENT, true);
            self.seller_group(p, cell(top, 0.51, 1.), !finder.ungrouped, input, s);
        } else {
            self.label(p, top, "Item name or base", 13. * s, ACCENT, true);
        }
        self.text_field(
            p,
            line(26, 32),
            Target::ItemName,
            &finder.text,
            "Search items",
            true,
            input,
            s,
        );
        let count = finder.row_count() as u32;
        if count > 0 {
            let list = line(58, count * ROW);
            fill(p, list, PANEL);
            let mut empty = true;
            for (row, (index, item)) in finder.suggestions().enumerate() {
                empty = false;
                let rect = line(58 + row as u32 * ROW, ROW);
                self.suggestion_row(p, rect, index, finder.cursor, input);
                let (name, detail) = match &item.name {
                    Some(name) => (name.as_str(), item.base.as_str()),
                    None => (item.base.as_str(), "Base"),
                };
                self.label(
                    p,
                    cell(rect, 0., 0.57),
                    name,
                    13. * s,
                    if item.name.is_some() { ACCENT } else { INK },
                    true,
                );
                self.label(p, cell(rect, 0.57, 1.), detail, 12. * s, MUTED, true);
            }
            if empty {
                self.label(p, list, "No matching items", 12. * s, MUTED, false);
            }
        }
        let price = line(64 + count * ROW, 32);
        self.label(p, cell(price, 0., 0.14), "Price", 13. * s, ACCENT, true);
        self.text_field(
            p,
            cell(price, 0.14, 0.31),
            Target::MinPrice,
            &finder.min_price,
            "Min",
            true,
            input,
            s,
        );
        self.text_field(
            p,
            cell(price, 0.32, 0.49),
            Target::MaxPrice,
            &finder.max_price,
            "Max",
            true,
            input,
            s,
        );
        self.choice_button(p, cell(price, 0.51, 1.), Menu::Currency, model, input, s);
        let filters = line(102 + count * ROW, 32);
        self.choice_button(p, cell(filters, 0., 0.49), Menu::Status, model, input, s);
        self.choice_button(p, cell(filters, 0.51, 1.), Menu::Indexed, model, input, s);
        let Some(item) = finder.selected() else {
            return;
        };
        let item_line = line(140, 32);
        if item.name.is_none() {
            self.choice_button(p, cell(item_line, 0., 0.49), Menu::Rarity, model, input, s);
        } else {
            self.label(
                p,
                cell(item_line, 0., 0.49),
                "Unique",
                13. * s,
                ACCENT,
                true,
            );
        }
        self.label(
            p,
            cell(item_line, 0.51, 0.72),
            "Item level",
            13. * s,
            ACCENT,
            true,
        );
        self.text_field(
            p,
            cell(item_line, 0.72, 0.85),
            Target::LevelMinimum,
            &model.level.min,
            "Min",
            true,
            input,
            s,
        );
        self.text_field(
            p,
            cell(item_line, 0.86, 1.),
            Target::LevelMaximum,
            &model.level.max,
            "Max",
            true,
            input,
            s,
        );

        let bar = line(ADD_Y, 32);
        let groups = &finder.groups;
        let group = groups.current();
        let page = groups.page;
        let pages = group.filters.len().div_ceil(Finder::PAGE);
        if model.can_add_stat() {
            self.button(
                p,
                cell(bar, 0., 0.34),
                Target::AddStat,
                "+ Add stat",
                input,
                s,
            );
        } else {
            self.label(p, cell(bar, 0., 0.34), "+ Add stat", 12. * s, MUTED, false);
        }
        if groups.count() == 0 {
            return;
        }
        if groups.can_add() {
            self.button(
                p,
                cell(bar, 0.35, 0.67),
                Target::AddGroup,
                "+ Group",
                input,
                s,
            );
        }
        if pages > 1 {
            if page > 0 {
                self.button(
                    p,
                    cell(bar, 0.7, 0.79),
                    Target::StatPage(page - 1),
                    "<",
                    input,
                    s,
                );
            }
            self.label(
                p,
                cell(bar, 0.79, 0.91),
                &format!("{}/{pages}", page + 1),
                12. * s,
                INK,
                false,
            );
            if page + 1 < pages {
                self.button(
                    p,
                    cell(bar, 0.91, 1.),
                    Target::StatPage(page + 1),
                    ">",
                    input,
                    s,
                );
            }
        }
        let head = line(GROUP_Y, 30);
        let index = groups.index();
        if groups.len() == 1 {
            self.label(p, cell(head, 0., 0.3), "Stat group", 13. * s, ACCENT, true);
        } else {
            if index > 0 {
                self.button(
                    p,
                    cell(head, 0., 0.08),
                    Target::StatGroup(index - 1),
                    "<",
                    input,
                    s,
                );
            }
            self.label(
                p,
                cell(head, 0.08, 0.22),
                &format!("{}/{}", index + 1, groups.len()),
                13. * s,
                ACCENT,
                false,
            );
            if index + 1 < groups.len() {
                self.button(
                    p,
                    cell(head, 0.22, 0.30),
                    Target::StatGroup(index + 1),
                    ">",
                    input,
                    s,
                );
            }
            self.icon_button(
                p,
                cell(head, 0.92, 1.),
                Target::RemoveGroup,
                Icon::Close,
                input,
                s,
            );
        }
        self.choice_button(p, cell(head, 0.31, 0.61), Menu::GroupMode, model, input, s);
        if Target::GroupMin.is_market_field(model) {
            self.text_field(
                p,
                cell(head, 0.62, 0.76),
                Target::GroupMin,
                &group.min,
                "Min",
                true,
                input,
                s,
            );
            if Target::GroupMax.is_market_field(model) {
                self.text_field(
                    p,
                    cell(head, 0.77, 0.91),
                    Target::GroupMax,
                    &group.max,
                    "Max",
                    true,
                    input,
                    s,
                );
            }
        } else {
            let enabled = group.filters.iter().filter(|f| !f.disabled).count();
            self.label(
                p,
                cell(head, 0.62, 0.91),
                &format!("{enabled} enabled"),
                12. * s,
                MUTED,
                false,
            );
        }
        for (i, f) in group
            .filters
            .iter()
            .enumerate()
            .skip(page * Finder::PAGE)
            .take(Finder::PAGE)
        {
            let y = STATS_Y + (i % Finder::PAGE) as u32 * STAT_ROW;
            let target = Target::ToggleStat(i);
            let rect = cell(line(y, STAT_ROW), 0., 0.62);
            self.hits.push(Hit { target, rect });
            let checkbox = Rect {
                x: rect.x + px(2, s),
                y: rect.y + px(13, s),
                width: px(14, s),
                height: px(14, s),
            };
            surface(
                p,
                checkbox,
                px(2, s),
                if input.hover == Some(target) {
                    INK
                } else {
                    ACCENT
                },
                PANEL,
                u(s),
            );
            if !f.disabled {
                fill(p, checkbox.inset(px(3, s)), ACCENT);
            }
            self.label(
                p,
                cell(line(y, 16), 0.05, 0.62),
                f.stat.source(),
                11. * s,
                MUTED,
                true,
            );
            self.label(
                p,
                cell(line(y + 15, 22), 0.05, 0.62),
                &f.stat.text.replace('\n', " / "),
                13. * s,
                if f.disabled { MUTED } else { INK },
                true,
            );
            let row = line(y + 5, 30);
            if f.disabled {
                self.label(p, cell(row, 0.62, 0.91), "Disabled", 12. * s, MUTED, false);
            } else if !f.stat.options.is_empty() {
                self.choice_button(
                    p,
                    cell(row, 0.62, 0.91),
                    Menu::StatOption(i),
                    model,
                    input,
                    s,
                );
            } else if f.stat.numeric {
                self.text_field(
                    p,
                    cell(row, 0.62, 0.76),
                    Target::StatMin(i),
                    &f.min,
                    "Min",
                    true,
                    input,
                    s,
                );
                self.text_field(
                    p,
                    cell(row, 0.77, 0.91),
                    Target::StatMax(i),
                    &f.max,
                    "Max",
                    true,
                    input,
                    s,
                );
            } else {
                self.label(p, cell(row, 0.62, 0.91), "Present", 12. * s, ACCENT, false);
            }
            self.icon_button(
                p,
                cell(row, 0.92, 1.),
                Target::RemoveStat(i),
                Icon::Close,
                input,
                s,
            );
        }
    }

    fn suggestion_row(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        index: usize,
        cursor: usize,
        input: &Interaction,
    ) {
        let target = Target::Suggestion(index);
        self.hits.push(Hit { target, rect });
        if input.hover == Some(target)
            || (cursor == index && !matches!(input.hover, Some(Target::Suggestion(_))))
        {
            fill(p, rect, rgba(53, 49, 37, 255));
        }
    }

    pub(super) fn paint_market(
        &mut self,
        p: &mut Recording,
        input: &Interaction,
        market: &Market,
        model: &EvaluateModel,
        size: (u32, u32),
        s: f32,
    ) {
        let current = model.visible
            && (model.evaluation.is_some()
                || model.finder.as_ref().is_some_and(|f| {
                    !f.choosing() && (f.selected().is_some() || f.exchange.is_some())
                }))
            && model.action == ItemAction::Evaluate;
        let library = &market.library;
        let picker = market.picker.as_ref();
        let editor = picker.and_then(|p| p.editor.as_ref());
        let (first, total) = if let Some(picker) = picker {
            (picker.first, library.folders.len())
        } else {
            (market.first, library.searches(market.folder).count())
        };
        let count = total.saturating_sub(first).min(PAGE) as u32;
        let (content, paged) = if market.links.is_some() {
            (165, false)
        } else if editor.is_some() {
            (148, false)
        } else if picker.is_some() {
            (84 + 36 * count, total > PAGE)
        } else if market.editing.is_some() {
            (191, false)
        } else {
            (80 + 45 * count.max(1), total > PAGE)
        };
        let body_height = content + if paged { 34 } else { 0 };
        let width = px(450, s);
        let height = px(
            28 + body_height + if market.error.is_some() { 26 } else { 0 },
            s,
        );
        let (x, y) = market.position.unwrap_or(((size.0 - width) / 2, px(64, s)));
        let panel = Rect {
            x: x.min(size.0 - width),
            y: y.min(size.1 - height),
            width,
            height,
        };
        let title = if let Some(links) = &market.links {
            if links.sharing {
                "Market - Share".into()
            } else if links.preview.is_some() {
                "Market - Import".into()
            } else {
                "Market - Links and import".into()
            }
        } else if editor.is_some() {
            "Market - Folder".to_string()
        } else if picker.is_some() {
            "Market - Folders".into()
        } else if market.editing.is_some() {
            "Market - Edit search".into()
        } else if model.league.is_empty() {
            "PoE2 - Market".into()
        } else {
            format!("PoE2 - Market ({})", model.league)
        };
        let body = self.window(p, input, panel, &title, "poe.market", s);
        let row = |y, h| Rect {
            x: body.x + px(10, s),
            y: body.y + px(y, s),
            width: body.width - 2 * px(10, s),
            height: px(h, s),
        };
        let button = |art: &mut Self, p: &mut Canvas, rect, action, label: &str| {
            art.button(p, rect, Target::Market(action), label, input, s);
        };
        if let Some(links) = &market.links {
            let busy = links.pending.is_some();
            if let Some(preview) = &links.preview {
                self.label(p, row(6, 26), &preview.name, 15. * s, ACCENT, true);
                self.label(
                    p,
                    row(34, 22),
                    &format!(
                        "Folders: {}     Favorites: {}",
                        preview.folders, preview.favorites
                    ),
                    13. * s,
                    INK,
                    false,
                );
                let dest = match market.folder {
                    Folder::Named(_) => library.path_label(market.folder),
                    _ if preview.folders > 0 => "Top level".to_string(),
                    _ => "Unfiled".to_string(),
                };
                self.label(
                    p,
                    row(59, 22),
                    &format!("Destination: {dest}"),
                    12. * s,
                    MUTED,
                    true,
                );
                button(self, p, row(90, 32), Action::AcceptImport, "Import");
            } else if links.sharing {
                let name = market
                    .editing
                    .map(|i| library.entries[i].name.as_str())
                    .or_else(|| {
                        editor
                            .and_then(|x| x.index)
                            .map(|i| library.folders[i].as_str())
                    })
                    .unwrap_or("");
                self.label(p, row(12, 32), name, 15. * s, ACCENT, true);
                if busy {
                    self.label(
                        p,
                        row(60, 32),
                        "Preparing share code...",
                        13. * s,
                        MUTED,
                        false,
                    );
                } else if links.exported.is_some() {
                    button(
                        self,
                        p,
                        row(60, 32),
                        Action::CopyLink,
                        if links.copied { "Copied" } else { "Copy code" },
                    );
                }
            } else {
                self.label(
                    p,
                    row(6, 22),
                    "Trade URL or Market share code",
                    13. * s,
                    ACCENT,
                    true,
                );
                self.text_field(
                    p,
                    row(30, 30),
                    Target::TradeUrl,
                    &links.input,
                    "Paste a link or favorite code",
                    !busy,
                    input,
                    s,
                );
                let actions = row(68, 32);
                if busy {
                    self.label(p, actions, "Checking filters...", 13. * s, MUTED, false);
                } else {
                    button(
                        self,
                        p,
                        cell(actions, 0., 0.48),
                        Action::ImportLink,
                        "Load filters",
                    );
                    let export = model.finder.as_ref().is_some_and(|f| {
                        !f.choosing() && (f.selected().is_some() || f.exchange.is_some())
                    });
                    if links.exported.is_some() {
                        button(
                            self,
                            p,
                            cell(actions, 0.5, 1.),
                            Action::CopyLink,
                            if links.copied { "Copied" } else { "Copy link" },
                        );
                    } else if export {
                        button(
                            self,
                            p,
                            cell(actions, 0.5, 1.),
                            Action::ExportLink,
                            "Create link",
                        );
                    }
                }
                let league = if model.league.is_empty() {
                    "current league"
                } else {
                    &model.league
                };
                self.label(
                    p,
                    row(102, 22),
                    &format!("Load into {league}"),
                    12. * s,
                    MUTED,
                    true,
                );
            }
            button(self, p, row(129, 28), Action::Back, "Back");
        } else if let Some(editor) = editor {
            self.label(
                p,
                cell(row(6, 24), 0., 0.65),
                "Folder name",
                13. * s,
                ACCENT,
                true,
            );
            if editor.index.is_some() {
                button(
                    self,
                    p,
                    cell(row(6, 24), 0.67, 1.),
                    Action::Share,
                    "Share folder",
                );
            }
            self.text_field(
                p,
                row(34, 28),
                Target::MarketName,
                &editor.name,
                "Name",
                true,
                input,
                s,
            );
            if editor.index.is_some() {
                button(
                    self,
                    p,
                    row(69, 32),
                    Action::RemoveFolder,
                    if market.confirm == Some(Action::RemoveFolder) {
                        "Confirm removal (keep searches in Unfiled)"
                    } else {
                        "Remove folder"
                    },
                );
            }
            let actions = row(106, 32);
            button(self, p, cell(actions, 0., 0.49), Action::Back, "Cancel");
            button(
                self,
                p,
                cell(actions, 0.5, 1.),
                Action::SaveFolder,
                if editor.index.is_some() {
                    "Save"
                } else {
                    "Create folder"
                },
            );
        } else if picker.is_some() {
            let choosing = market.editing.is_some();
            let header = row(8, 32);
            button(self, p, cell(header, 0., 0.32), Action::Back, "Back");
            button(
                self,
                p,
                cell(header, 0.63, 1.),
                Action::NewFolder,
                "New folder",
            );
            let filters = row(44, 32);
            if !choosing {
                button(
                    self,
                    p,
                    cell(filters, 0., 0.49),
                    Action::Choose(Folder::All),
                    "All searches",
                );
            }
            button(
                self,
                p,
                cell(filters, if choosing { 0. } else { 0.5 }, 1.),
                Action::Choose(Folder::Unfiled),
                "Unfiled",
            );
            for (offset, (index, name)) in library
                .folders
                .iter()
                .enumerate()
                .skip(first)
                .take(PAGE)
                .enumerate()
            {
                let rect = row(80 + 36 * offset as u32, 32);
                let folder = Folder::Named(index);
                let select = cell(rect, 0., if choosing { 1. } else { 0.79 });
                button(
                    self,
                    p,
                    select,
                    Action::Choose(folder),
                    &library.path_label(folder),
                );
                marker(p, select, library.colors.get(name), s);
                if !choosing {
                    button(
                        self,
                        p,
                        cell(rect, 0.8, 1.),
                        Action::EditFolder(index),
                        "Edit",
                    );
                }
            }
        } else if let Some(index) = market.editing {
            let entry = &library.entries[index];
            if entry.shareable() {
                self.label(
                    p,
                    cell(row(6, 24), 0., 0.65),
                    &entry.summary(),
                    12. * s,
                    MUTED,
                    true,
                );
                button(
                    self,
                    p,
                    cell(row(6, 24), 0.67, 1.),
                    Action::Share,
                    "Share favorite",
                );
            } else {
                self.label(p, row(6, 24), &entry.summary(), 12. * s, MUTED, true);
            }
            self.text_field(
                p,
                row(34, 28),
                Target::MarketName,
                &market.name,
                "Name",
                true,
                input,
                s,
            );
            let folder = row(70, 32);
            self.label(
                p,
                cell(folder, 0., 0.61),
                library.label(market.destination),
                13. * s,
                ACCENT,
                true,
            );
            button(
                self,
                p,
                cell(folder, 0.62, 1.),
                Action::Folders,
                "Change folder",
            );
            let confirm = market.confirm;
            if current {
                button(
                    self,
                    p,
                    cell(row(106, 32), 0., 0.65),
                    Action::Replace,
                    if confirm == Some(Action::Replace) {
                        "Confirm replacing filters"
                    } else {
                        "Use current filters"
                    },
                );
            }
            button(
                self,
                p,
                cell(row(106, 32), 0.66, 1.),
                Action::Delete,
                if confirm == Some(Action::Delete) {
                    "Confirm delete"
                } else {
                    "Delete"
                },
            );
            button(
                self,
                p,
                cell(row(148, 32), 0., 0.49),
                Action::Back,
                "Cancel",
            );
            button(self, p, cell(row(148, 32), 0.5, 1.), Action::Save, "Save");
        } else {
            let header = row(8, 32);
            let save = current && !market.unavailable;
            let left = if market.unavailable {
                0.
            } else if save {
                0.19
            } else {
                0.30
            };
            let right = if save { 0.66 } else { 1. };
            let split = (left + right) / 2.;
            if !market.unavailable {
                button(
                    self,
                    p,
                    cell(header, 0., left - 0.01),
                    Action::Folders,
                    "Folders",
                );
                button(
                    self,
                    p,
                    cell(row(43, 22), 0.4, 0.66),
                    Action::Alerts,
                    model.live.mode.label(),
                );
                self.label(
                    p,
                    cell(row(43, 24), 0., 0.39),
                    library.label(market.folder),
                    13. * s,
                    ACCENT,
                    true,
                );
            }
            button(
                self,
                p,
                cell(header, left, split - 0.01),
                Action::NewSearch,
                "New search",
            );
            button(
                self,
                p,
                cell(header, split, right),
                Action::Exchange,
                "Exchange",
            );
            if save {
                button(
                    self,
                    p,
                    cell(header, right + 0.01, 1.),
                    Action::SaveCurrent,
                    "Save current filters",
                );
            }
            button(
                self,
                p,
                cell(row(43, 22), 0.67, 1.),
                Action::Links,
                "Links / import",
            );
            if total == 0 && !market.unavailable {
                self.label(p, row(73, 36), "No saved searches", 12. * s, MUTED, false);
            }
            for (offset, (i, entry)) in library
                .searches(market.folder)
                .skip(first)
                .take(PAGE)
                .enumerate()
            {
                let top = 68 + 45 * offset as u32;
                let live = entry.supports_live();
                let actions = if live { 0.55 } else { 0.66 };
                let run = if live { 0.70 } else { 0.82 };
                fill(p, row(top, 1), BORDER);
                marker(p, row(top + 5, 34), entry.color.as_ref(), s);
                let mut summary = entry.summary();
                if market.folder == Folder::All
                    && let Some(folder) = &entry.folder
                {
                    summary = format!("{folder} / {summary}");
                }
                self.label(
                    p,
                    cell(
                        row(top + 3, 21),
                        if entry.color.is_some() { 0.02 } else { 0. },
                        actions - 0.01,
                    ),
                    &entry.name,
                    13. * s,
                    INK,
                    true,
                );
                self.label(
                    p,
                    cell(
                        row(top + 23, 18),
                        if entry.color.is_some() { 0.02 } else { 0. },
                        actions - 0.01,
                    ),
                    &summary,
                    11. * s,
                    MUTED,
                    true,
                );
                button(
                    self,
                    p,
                    cell(row(top + 7, 31), actions, run),
                    Action::Edit(i),
                    "Edit",
                );
                button(
                    self,
                    p,
                    cell(row(top + 7, 31), run, if live { 0.85 } else { 1. }),
                    Action::Run(i),
                    "Run",
                );
                if live {
                    button(
                        self,
                        p,
                        cell(row(top + 7, 31), 0.85, 1.),
                        Action::Live(i),
                        "Live",
                    );
                }
            }
        }
        if paged {
            let bottom = row(content - 6, 32);
            self.label(
                p,
                bottom,
                &format!("{} / {}", first / PAGE + 1, total.div_ceil(PAGE)),
                12. * s,
                MUTED,
                false,
            );
            if first > 0 {
                button(
                    self,
                    p,
                    cell(bottom, 0., 0.28),
                    Action::Previous,
                    "Previous",
                );
            }
            if first + PAGE < total {
                button(self, p, cell(bottom, 0.72, 1.), Action::Next, "Next");
            }
        }
        if let Some(error) = &market.error {
            self.label(
                p,
                row(body_height - 3, 23),
                error,
                12. * s,
                rgba(245, 137, 114, 255),
                false,
            );
        }
    }
}
