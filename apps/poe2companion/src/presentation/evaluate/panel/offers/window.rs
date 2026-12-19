use super::*;
use crate::domain::offers::window::Visibility;

impl PanelArtwork {
    pub(super) fn paint_offer_layout(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        input: &Interaction,
        inbox: &Inbox,
        s: f32,
    ) {
        let row = |n: u32| Rect {
            x: rect.x + px(12, s),
            y: rect.y + px(4 + n * 30, s),
            width: rect.width.saturating_sub(px(24, s)),
            height: px(30, s),
        };
        let window = inbox.options.window;
        self.item_label(p, row(0), "Trade window", 16. * s, ACCENT);
        for (idx, label, value, change) in [
            (
                2,
                "Show window",
                match window.visibility {
                    Visibility::WithOffers => "With offers",
                    Visibility::Always => "Always",
                    Visibility::Hidden => "Never",
                },
                Change::Visibility,
            ),
            (
                3,
                "Offer layout",
                if window.compact { "Compact" } else { "Default" },
                Change::Compact,
            ),
            (
                4,
                "List direction",
                if window.bottom_up {
                    "Bottom to top"
                } else {
                    "Top to bottom"
                },
                Change::Direction,
            ),
            (
                5,
                "Position",
                if window.pinned { "Pinned" } else { "Movable" },
                Change::Pin,
            ),
        ] {
            self.label(p, cell(row(idx), 0., 0.54), label, 13. * s, INK, true);
            self.button(
                p,
                cell(row(idx), 0.54, 1.),
                Target::Offer(Action::Window(change)),
                value,
                input,
                s,
            );
        }
        for (idx, label, value, less, more) in [
            (
                7,
                "Maximum height",
                window.height,
                Change::Height(-10),
                Change::Height(10),
            ),
            (
                8,
                "Collapsed background",
                window.opacity,
                Change::Opacity(-10),
                Change::Opacity(10),
            ),
        ] {
            let value = value.clamp(30, 100);
            self.label(p, cell(row(idx), 0., 0.54), label, 13. * s, INK, true);
            self.label(
                p,
                cell(row(idx), 0.65, 0.89),
                &format!("{value}%"),
                13. * s,
                ACCENT,
                false,
            );
            for (start, change, icon, enabled) in [
                (0.54, less, Icon::Minus, value > 30),
                (0.89, more, Icon::Plus, value < 100),
            ] {
                if enabled {
                    self.icon_button(
                        p,
                        cell(row(idx), start, start + 0.11),
                        Target::Offer(Action::Window(change)),
                        icon,
                        input,
                        s,
                    );
                }
            }
        }
        if let Some(error) = &inbox.error {
            self.label(p, row(10), error, 12. * s, ACCENT, false);
        }
        self.button(
            p,
            cell(row(12), 0., 0.32),
            Target::Offer(Action::Layout),
            "Back",
            input,
            s,
        );
        self.button(
            p,
            cell(row(12), 0.55, 1.),
            Target::Offer(Action::Window(Change::ResetPosition)),
            "Reset position",
            input,
            s,
        );
    }
}
