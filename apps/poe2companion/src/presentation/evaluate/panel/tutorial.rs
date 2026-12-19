use super::*;
use crate::{domain::preferences::tips::Tip, presentation::tutorial::Hint};

impl PanelArtwork {
    pub(super) fn paint_tip(
        &mut self,
        p: &mut Recording,
        hint: Hint,
        input: &Interaction,
        size: (u32, u32),
        s: f32,
    ) -> Rect {
        let (prompt, action) = match hint.kind {
            Tip::Inventory | Tip::Price => ("Hover an item and press", "to check its price."),
            Tip::Waystone => (
                "Hover a Waystone and press",
                "to check for dangerous modifiers.",
            ),
            Tip::Market => ("Press", "to save and reuse Market searches."),
            Tip::Dps => (
                "Hover a weapon and press",
                "to check its damage per second.",
            ),
        };
        let width = px(244, s).min(size.0);
        let font = 13. * s;
        let keys = hint.chord.label();
        let cap = (text_width(&self.ui, &keys, font).ceil() as u32 + px(18, s)).min(width);
        let label = text_width(&self.ui, prompt, font).ceil() as u32 + px(12, s);
        let wrap = label + cap + px(18, s) > width;
        let height = px(if wrap { 118 } else { 92 }, s).min(size.1);
        // PoE centers a capped play area on ultrawide screens. The side
        // panels scale with the screen height, not the companion zoom.
        let left = size.0.saturating_sub(size.1 * 12 / 5) / 2;
        let right = size.0 - left;
        let side = (size.1 * 8 + 6) / 13;
        let (x, mut y) = match hint.kind {
            Tip::Inventory | Tip::Waystone => (
                right.saturating_sub(side + width),
                ((size.1 as f32 / 1.862) as u32).saturating_sub(height),
            ),
            Tip::Market => (left + side, (size.1 as f32 / 12.272) as u32),
            Tip::Price | Tip::Dps => (right.saturating_sub(width), (size.1 - height) / 2),
        };
        if input.hud.mini.is_some() && x + width + px(223, s) > size.0 {
            y = y.max(px(148, s));
        } else if input.hud.gear {
            y = y.max(px(44, s));
        }
        let rect = Rect {
            x: x.min(size.0 - width),
            y: y.min(size.1 - height),
            width,
            height,
        };
        p.section(Key::new("poe.tip", 0), rect);
        p.fill(rect, px(3, s), rgba(22, 21, 18, 248));
        let bar = Rect {
            height: px(28, s).min(width),
            ..rect
        };
        let close = Rect {
            x: bar.x + width - bar.height,
            width: bar.height,
            ..bar
        };
        self.label(
            p,
            Rect {
                width: width - bar.height,
                ..bar
            },
            "Retinue - Tip",
            12. * s,
            MUTED,
            false,
        );
        self.icon_button(
            p,
            close,
            Target::DismissTip(hint.kind),
            Icon::Close,
            input,
            s,
        );
        let line = Rect {
            x: rect.x + px(6, s),
            y: rect.y + px(36, s),
            width: width.saturating_sub(px(12, s)),
            height: px(24, s),
        };
        self.label(p, line, prompt, font, INK, true);
        let key = Rect {
            x: if wrap {
                rect.x + px(12, s)
            } else {
                line.x + label
            },
            y: line.y + if wrap { px(26, s) } else { 0 },
            width: cap,
            ..line
        };
        p.fill(key, px(3, s), rgba(56, 52, 42, 255));
        self.label(p, key, &keys, font, ACCENT, false);
        self.label(
            p,
            Rect {
                y: key.y + px(24, s),
                ..line
            },
            action,
            font,
            INK,
            true,
        );
        rect
    }
}
