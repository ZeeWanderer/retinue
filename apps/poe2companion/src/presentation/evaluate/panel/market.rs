use super::*;
use crate::presentation::evaluate::evaluate_model::Finder;
use crate::presentation::evaluate::market::{Action, Folder, Market, PAGE};

const ROW: u32 = 28;

pub(super) fn form_height(finder: &Finder) -> f32 {
    if finder.catalog.is_none() {
        36.
    } else {
        134. + ROW as f32 * finder.row_count() as f32
    }
}

impl PanelArtwork {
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
            self.label(p, area, "Item search", 14. * s, ACCENT, false);
            return;
        }
        let line = |y, h| Rect {
            y: area.y + px(y, s),
            height: px(h, s),
            ..area
        };
        let top = line(0, 22);
        self.label(
            p,
            cell(top, 0., 0.45),
            "Item name or base",
            13. * s,
            ACCENT,
            true,
        );
        if let Some(item) = finder.selected() {
            let kind = if item.name.is_some() {
                &item.base
            } else {
                "Any rarity"
            };
            self.label(p, cell(top, 0.45, 1.), kind, 12. * s, MUTED, false);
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
                let target = Target::Suggestion(index);
                self.hits.push(Hit { target, rect });
                if input.hover == Some(target)
                    || (finder.cursor == index
                        && !matches!(input.hover, Some(Target::Suggestion(_))))
                {
                    fill(p, rect, rgba(53, 49, 37, 255));
                }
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
        self.label(p, cell(price, 0., 0.21), "Max price", 13. * s, ACCENT, true);
        self.text_field(
            p,
            cell(price, 0.21, 0.49),
            Target::MaxPrice,
            &finder.max_price,
            "Any",
            true,
            input,
            s,
        );
        self.choice_button(p, cell(price, 0.51, 1.), Menu::Currency, model, input, s);
        let filters = line(102 + count * ROW, 32);
        self.choice_button(p, cell(filters, 0., 0.49), Menu::Status, model, input, s);
        self.choice_button(p, cell(filters, 0.51, 1.), Menu::Indexed, model, input, s);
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
                || model
                    .finder
                    .as_ref()
                    .is_some_and(|f| f.selected().is_some()))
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
        let (content, paged) = if editor.is_some() {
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
        let title = if editor.is_some() {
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
        if let Some(editor) = editor {
            self.label(p, row(6, 24), "Folder name", 13. * s, ACCENT, true);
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
                button(self, p, select, Action::Choose(folder), name);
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
            self.label(p, row(6, 24), &entry.summary(), 12. * s, MUTED, true);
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
            let split = if market.unavailable {
                0.
            } else if current {
                0.29
            } else {
                0.5
            };
            if !market.unavailable {
                button(
                    self,
                    p,
                    cell(header, 0., split - 0.01),
                    Action::Folders,
                    "Folders",
                );
                self.label(
                    p,
                    row(43, 24),
                    library.label(market.folder),
                    13. * s,
                    ACCENT,
                    true,
                );
            }
            button(
                self,
                p,
                cell(
                    header,
                    split,
                    if current && !market.unavailable {
                        0.61
                    } else {
                        1.
                    },
                ),
                Action::NewSearch,
                "New search",
            );
            if current && !market.unavailable {
                button(
                    self,
                    p,
                    cell(header, 0.62, 1.),
                    Action::SaveCurrent,
                    "Save current filters",
                );
            }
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
                fill(p, row(top, 1), BORDER);
                let mut summary = entry.summary();
                if market.folder == Folder::All
                    && let Some(folder) = &entry.folder
                {
                    summary = format!("{folder} / {summary}");
                }
                self.label(
                    p,
                    cell(row(top + 3, 21), 0., 0.65),
                    &entry.name,
                    13. * s,
                    INK,
                    true,
                );
                self.label(
                    p,
                    cell(row(top + 23, 18), 0., 0.65),
                    &summary,
                    11. * s,
                    MUTED,
                    true,
                );
                button(
                    self,
                    p,
                    cell(row(top + 7, 31), 0.66, 0.82),
                    Action::Edit(i),
                    "Edit",
                );
                button(
                    self,
                    p,
                    cell(row(top + 7, 31), 0.82, 1.),
                    Action::Run(i),
                    "Run",
                );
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
