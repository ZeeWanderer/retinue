use super::*;
use crate::presentation::evaluate::evaluate_model::Exchange;

pub(super) const HEIGHT: u32 = 148;

impl PanelArtwork {
    pub(super) fn paint_exchange(
        &mut self,
        p: &mut Canvas,
        area: Rect,
        finder: &Finder,
        exchange: &Exchange,
        model: &EvaluateModel,
        input: &Interaction,
        s: f32,
    ) {
        let row = |y, h| Rect {
            y: area.y + px(y, s),
            height: px(h, s),
            ..area
        };
        if let Some(side) = exchange.picker {
            let selected = exchange.side(side);
            let title = format!("{} ({})", side.label(), selected.len());
            self.label(p, cell(row(0, 22), 0., 0.78), &title, 13. * s, ACCENT, true);
            if !selected.is_empty() {
                self.button(
                    p,
                    cell(row(0, 22), 0.8, 1.),
                    Target::ExchangeClear,
                    "Clear",
                    input,
                    s,
                );
            }
            self.text_field(
                p,
                row(26, 32),
                Target::ItemName,
                &finder.text,
                "Search exchange items",
                true,
                input,
                s,
            );
            let list = row(64, ROW * Finder::ROWS as u32);
            fill(p, list, PANEL);
            if finder.currency_suggestions().next().is_none() {
                self.label(p, list, "No matching items", 13. * s, MUTED, false);
            }
            for (n, (index, choice)) in finder.currency_suggestions().enumerate() {
                let r = row(64 + n as u32 * ROW, ROW);
                self.suggestion_row(p, r, index, finder.cursor, input);
                let checked = selected.contains(choice);
                let box_rect = Rect {
                    x: r.x + px(6, s),
                    y: r.y + px(7, s),
                    width: px(14, s),
                    height: px(14, s),
                };
                surface(
                    p,
                    box_rect,
                    px(2, s),
                    if checked { ACCENT } else { MUTED },
                    PANEL,
                    u(s),
                );
                if checked {
                    fill(p, box_rect.inset(px(3, s)), ACCENT);
                }
                self.label(
                    p,
                    cell(r, 0.06, 1.),
                    &choice.text,
                    13. * s,
                    if checked { ACCENT } else { INK },
                    true,
                );
            }
            return;
        }
        for (side, y) in [(Side::Have, 0), (Side::Want, 38)] {
            let r = row(y, 32);
            self.label(p, cell(r, 0., 0.14), side.label(), 13. * s, ACCENT, true);
            let text = exchange.label(side);
            let target = Target::ExchangeSide(side);
            let rect = cell(r, 0.14, 0.83);
            self.hits.push(Hit { target, rect });
            surface(
                p,
                rect,
                px(4, s),
                BORDER,
                if input.hover == Some(target) {
                    rgba(37, 36, 30, 255)
                } else {
                    rgba(22, 21, 18, 255)
                },
                u(s),
            );
            let count = exchange.side(side).len();
            let label = if count > 1 {
                format!("({count}) {text}")
            } else if count == 0 {
                "Select items".into()
            } else {
                text
            };
            self.label(
                p,
                cell(rect, 0., 0.92),
                &label,
                13. * s,
                if count > 0 { INK } else { MUTED },
                true,
            );
            Self::menu_chevron(p, rect, s);
        }
        self.button(
            p,
            cell(row(19, 32), 0.84, 1.),
            Target::ExchangeSwap,
            "Swap",
            input,
            s,
        );
        let filters = row(76, 32);
        self.choice_button(p, cell(filters, 0., 0.48), Menu::Status, model, input, s);
        self.seller_group(p, cell(filters, 0.51, 1.), exchange.collapse, input, s);
        let stock = row(114, 32);
        self.label(
            p,
            cell(stock, 0., 0.32),
            "Stock count",
            13. * s,
            ACCENT,
            true,
        );
        self.text_field(
            p,
            cell(stock, 0.33, 0.65),
            Target::StockMin,
            &exchange.min,
            "Min",
            true,
            input,
            s,
        );
        self.text_field(
            p,
            cell(stock, 0.67, 1.),
            Target::StockMax,
            &exchange.max,
            "Max",
            true,
            input,
            s,
        );
    }
}
