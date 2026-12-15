use super::*;
use crate::presentation::progress::Totals;

impl PanelArtwork {
    pub(super) fn paint_recap(&mut self, p: &mut Canvas, rect: Rect, i: &Interaction, s: f32) {
        let row = |top, height| Rect {
            x: rect.x + px(6, s),
            y: rect.y + px(top, s),
            width: rect.width.saturating_sub(px(12, s)),
            height: px(height, s),
        };
        self.item_label(p, row(4, 27), "Session recap", 16. * s, ACCENT);
        let footer = row(214, 30);
        self.button(
            p,
            cell(footer, 0., 0.40),
            Target::Menu(Menu::Settings),
            "Back",
            i,
            s,
        );
        let Some(recap) = &i.recap else {
            self.label(
                p,
                row(93, 32),
                "Waiting for character data",
                13. * s,
                MUTED,
                false,
            );
            return;
        };
        let (area, visit) = recap
            .area
            .as_ref()
            .map(|(name, stats)| (name.as_str(), *stats))
            .unwrap_or(("Area unavailable", Totals::default()));
        self.label(p, row(31, 21), area, 13. * s, INK, false);
        let header = row(53, 26);
        let session = |r| cell(r, 0.30, 0.65);
        let here = |r| cell(r, 0.65, 1.);
        self.label(p, session(header), "Session", 12. * s, ACCENT, false);
        self.label(p, here(header), "This area", 12. * s, ACCENT, false);
        for y in [79, 184] {
            fill(p, row(y, 1), BORDER);
        }
        let all = recap.session;
        for (index, (name, total, local)) in [
            ("Time", duration(all.seconds), duration(visit.seconds)),
            ("Net XP", signed(all.xp), signed(visit.xp)),
            ("Net gold", signed(all.gold), signed(visit.gold)),
            ("Deaths", count(all.deaths), count(visit.deaths)),
        ]
        .into_iter()
        .enumerate()
        {
            let band = row(80 + 26 * index as u32, 26);
            self.label(p, cell(band, 0., 0.30), name, 12. * s, MUTED, true);
            self.label(p, session(band), &total, 12. * s, INK, false);
            self.label(p, here(band), &local, 12. * s, INK, false);
        }
        if let Some(pace) = recap.pace {
            self.label(p, row(185, 29), &pace.label(), 12. * s, ACCENT, false);
        }
        self.button(
            p,
            cell(footer, 0.40, 1.),
            Target::ResetSession,
            if i.confirm_reset {
                "Confirm restart"
            } else {
                "Restart session"
            },
            i,
            s,
        );
    }
}

fn duration(seconds: Option<u64>) -> String {
    seconds.map_or_else(
        || "-".into(),
        |n| format!("{}:{:02}:{:02}", n / 3600, n / 60 % 60, n % 60),
    )
}

fn signed(value: Option<i64>) -> String {
    match value {
        None => "-".into(),
        Some(0) => "0".into(),
        Some(n) => format!("{n:+}"),
    }
}

fn count(value: Option<u64>) -> String {
    value.map_or_else(|| "-".into(), |n| n.to_string())
}
