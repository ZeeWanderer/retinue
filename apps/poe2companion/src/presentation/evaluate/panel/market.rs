use super::*;
use crate::presentation::evaluate::evaluate_model::Finder;
use crate::presentation::evaluate::market::{Action, Market, PAGE};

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
        let paged = market.entries.len() > PAGE;
        let count = market.entries.len().min(PAGE).max(1) as u32;
        let body_height = if market.editing.is_some() {
            155
        } else {
            58 + 45 * count + if paged { 34 } else { 0 }
        };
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
        let body = self.window(p, input, panel, "PoE2 - Market", "poe.market", s);
        let row = |y, h| Rect {
            x: body.x + px(10, s),
            y: body.y + px(y, s),
            width: body.width - 2 * px(10, s),
            height: px(h, s),
        };
        let button = |art: &mut Self, p: &mut Canvas, rect, action, label: &str| {
            art.button(p, rect, Target::Market(action), label, input, s);
        };
        if let Some(index) = market.editing {
            let entry = &market.entries[index];
            self.label(p, row(6, 24), &entry.summary(), 12. * s, MUTED, true);
            self.text_field(
                p,
                row(34, 28),
                Target::SearchName,
                &market.name,
                "Name",
                true,
                input,
                s,
            );
            let confirm = market.confirm;
            if current {
                button(
                    self,
                    p,
                    cell(row(70, 32), 0., 0.65),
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
                cell(row(70, 32), 0.66, 1.),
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
                cell(row(112, 32), 0., 0.49),
                Action::Back,
                "Cancel",
            );
            button(
                self,
                p,
                cell(row(112, 32), 0.5, 1.),
                Action::Rename,
                "Save name",
            );
        } else {
            let header = row(8, 32);
            let title = if model.league.is_empty() || current {
                "Saved searches".into()
            } else {
                format!("Saved searches ({})", model.league)
            };
            self.label(
                p,
                cell(header, 0., if current { 0.34 } else { 0.72 }),
                &title,
                13. * s,
                ACCENT,
                true,
            );
            button(
                self,
                p,
                cell(
                    header,
                    if current { 0.34 } else { 0.72 },
                    if current { 0.6 } else { 1. },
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
            if market.entries.is_empty() && !market.unavailable {
                self.label(p, row(51, 36), "No saved searches", 12. * s, MUTED, false);
            }
            for (i, entry) in market
                .entries
                .iter()
                .enumerate()
                .skip(market.first)
                .take(PAGE)
            {
                let top = 46 + 45 * (i - market.first) as u32;
                fill(p, row(top, 1), BORDER);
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
                    &entry.summary(),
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
            if paged {
                let bottom = row(48 + 45 * count, 32);
                self.label(
                    p,
                    bottom,
                    &format!(
                        "{} / {}",
                        market.first / PAGE + 1,
                        market.entries.len().div_ceil(PAGE)
                    ),
                    12. * s,
                    MUTED,
                    false,
                );
                if market.first > 0 {
                    button(
                        self,
                        p,
                        cell(bottom, 0., 0.28),
                        Action::Previous,
                        "Previous",
                    );
                }
                if market.first + PAGE < market.entries.len() {
                    button(self, p, cell(bottom, 0.72, 1.), Action::Next, "Next");
                }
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
