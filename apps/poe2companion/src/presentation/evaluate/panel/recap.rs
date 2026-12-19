use super::*;
use crate::domain::client_log::area::{Area, Kind};
use crate::presentation::progress::{Mini, Totals};

pub(super) const WIDTH: u32 = 462;
pub(super) const ROWS: usize = 10;
const PAGE: usize = 4;

impl PanelArtwork {
    pub(super) fn paint_mini(
        &self,
        p: &mut Recording,
        size: (u32, u32),
        page: &Mini,
        closing: Option<u8>,
        s: f32,
    ) -> Rect {
        let rect = Rect {
            x: size.0.saturating_sub(px(223, s)),
            y: px(44, s),
            width: px(215, s),
            height: px(96, s),
        };
        p.section(Key::new("poe.mini-session", 0), rect);
        p.fill(rect, px(4, s), rgba(17, 17, 14, 208));
        let (pad, height, font) = match page {
            Mini::Summary(_) => (4, 22, 13. * s),
            _ => (3, 18, 12. * s),
        };
        let mut row = |index: u32, label: &str, value: &str, split: f32| {
            let band = Rect {
                x: rect.x + px(4, s),
                y: rect.y + px(pad + height * index, s),
                width: rect.width.saturating_sub(px(8, s)),
                height: px(height, s),
            };
            self.label(
                p,
                cell(band, 0., split),
                label,
                font,
                if index == 0 { ACCENT } else { MUTED },
                true,
            );
            self.label(
                p,
                cell(band, split, 1.),
                value,
                font,
                if index == 0 { ACCENT } else { INK },
                false,
            );
        };
        match page {
            Mini::Summary(totals) => {
                row(0, "Session", &duration(totals.seconds), 0.43);
                row(1, "Net XP", &signed(totals.xp), 0.43);
                row(2, "Net gold", &signed(totals.gold), 0.43);
                row(3, "Deaths", &count(totals.deaths), 0.43);
            }
            Mini::Areas(activity) => {
                row(0, "Recent areas", "Time", 0.61);
                for (i, visit) in activity.recent.iter().take(PAGE).enumerate() {
                    row(
                        i as u32 + 1,
                        visit.name.as_deref().unwrap_or("-"),
                        &duration(visit.elapsed_seconds),
                        0.61,
                    );
                }
            }
            Mini::Trades(trades) => {
                row(0, "Marked done", "Price", 0.58);
                for (i, trade) in trades.iter().enumerate() {
                    let verb = if trade.sale { "Sold" } else { "Bought" };
                    row(
                        i as u32 + 1,
                        &format!("{verb}: {}", trade.item),
                        trade.price.as_deref().unwrap_or("-"),
                        0.58,
                    );
                }
            }
        }
        if let Some(seconds) = closing {
            let band = Rect {
                x: rect.x,
                y: rect.y + rect.height,
                width: rect.width,
                height: px(24, s),
            };
            p.section(Key::new("poe.mini-close", 0), band);
            p.fill(band, px(3, s), rgba(17, 17, 14, 216));
            self.label(
                p,
                band,
                &format!("Closing in {seconds}s"),
                12. * s,
                ACCENT,
                false,
            );
            return rect.union(band);
        }
        rect
    }

    pub(super) fn paint_summary(
        &self,
        p: &mut Canvas,
        rect: Rect,
        recap: &crate::presentation::progress::Recap,
        context: Option<Area>,
        s: f32,
    ) {
        let row = |top, height| Rect {
            x: rect.x + px(6, s),
            y: rect.y + px(top, s),
            width: rect.width.saturating_sub(px(12, s)),
            height: px(height, s),
        };
        self.item_label(p, row(4, 27), "Session recap", 16. * s, ACCENT);
        let (area, visit) = recap
            .area
            .as_ref()
            .map(|(name, stats)| (name.as_str(), *stats))
            .unwrap_or(("Area unavailable", Totals::default()));
        let area_line;
        let area = if let Some(info) = context.filter(|_| recap.area.is_some()) {
            let activity = match info.kind {
                Kind::WellOfSouls if !area.contains("Well of Souls") => "Well of Souls   ",
                Kind::Expedition => "Expedition   ",
                _ => "",
            };
            area_line = format!("{activity}Lv. {}   /   {area}", info.level);
            &area_line
        } else {
            area
        };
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
        if let (Some(town), Some(field)) = (recap.time_in(true), recap.time_in(false)) {
            self.label(
                p,
                cell(row(214, 26), 0., 0.5),
                &format!("Town / hideout   {}", duration(Some(town))),
                12. * s,
                ACCENT,
                false,
            );
            self.label(
                p,
                cell(row(214, 26), 0.5, 1.),
                &format!("Outside   {}", duration(Some(field))),
                12. * s,
                INK,
                false,
            );
            let all = town
                .saturating_add(field)
                .max(recap.session.seconds.unwrap_or(0))
                .max(1) as f32;
            let bar = row(244, 4);
            fill(p, bar, BORDER);
            if town > 0 {
                fill(p, cell(bar, 0., town as f32 / all), ACCENT);
            }
            if field > 0 {
                fill(
                    p,
                    cell(
                        bar,
                        town as f32 / all,
                        town.saturating_add(field) as f32 / all,
                    ),
                    INK,
                );
            }
        }
    }

    pub(super) fn paint_recap(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        i: &Interaction,
        model: &EvaluateModel,
        s: f32,
    ) {
        use RecapPage::*;
        let row = |top, height| Rect {
            x: rect.x + px(6, s),
            y: rect.y + px(top, s),
            width: rect.width.saturating_sub(px(12, s)),
            height: px(height, s),
        };
        let (title, areas, trades) = match i.recap_page {
            Summary => ("Session recap", (Areas(0), "Areas"), (Trades(0), "Trades")),
            Areas(_) => ("Recent areas", (Summary, "Overview"), (Trades(0), "Trades")),
            Trades(_) => ("Session trades", (Areas(0), "Areas"), (Summary, "Overview")),
        };
        if i.recap_page != Summary || i.recap.is_none() {
            self.item_label(p, row(4, 27), title, 16. * s, ACCENT);
        }
        self.button(
            p,
            cell(row(4, 24), 0.75, 1.),
            Target::CycleAfk,
            model.log.label(),
            i,
            s,
        );
        if !matches!(i.recap_page, Trades(_)) {
            self.button(
                p,
                cell(row(4, 24), 0., 0.25),
                Target::ToggleAreaLog,
                model.log.area_label(),
                i,
                s,
            );
        }
        let footer = row(270, 32);
        for (start, end, target, label) in [
            (0., 0.14, Target::Menu(Menu::Settings), "Back"),
            (0.14, 0.33, Target::RecapPage(areas.0), areas.1),
            (0.33, 0.52, Target::RecapPage(trades.0), trades.1),
            (
                0.52,
                0.71,
                Target::ToggleMini,
                if i.show_mini { "Mini: on" } else { "Mini: off" },
            ),
        ] {
            self.button(p, cell(footer, start, end), target, label, i, s);
        }
        if i.recap.is_some() {
            self.button(
                p,
                cell(footer, 0.71, 1.),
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
        match (i.recap_page, &i.recap) {
            (Trades(page), _) => {
                let inbox = &model.offers;
                self.button(
                    p,
                    cell(row(4, 24), 0., 0.25),
                    Target::TradeUnit,
                    inbox.ledger.unit(),
                    i,
                    s,
                );
                if inbox.ledger.history.is_empty() {
                    let label = if inbox.options.enabled {
                        "No offers marked Done yet"
                    } else {
                        "Trade offers are off"
                    };
                    self.label(p, row(93, 32), label, 13. * s, MUTED, false);
                } else {
                    self.paint_trades(p, i, &inbox.ledger, page, row(32, 230), s);
                }
            }
            (Areas(page), Some(recap)) => self.paint_visits(p, i, recap, page, row(32, 230), s),
            (Summary, Some(recap)) => {
                self.paint_summary(p, rect, recap, model.log.current_area(), s)
            }
            (_, None) => self.label(
                p,
                row(93, 32),
                "Waiting for character data",
                13. * s,
                MUTED,
                false,
            ),
        }
    }

    fn paint_trades(
        &mut self,
        p: &mut Canvas,
        i: &Interaction,
        ledger: &crate::domain::offers::ledger::Ledger,
        page: usize,
        body: Rect,
        s: f32,
    ) {
        let row = |top, height| Rect {
            y: body.y + px(top, s),
            height: px(height, s),
            ..body
        };
        let t = ledger.totals;
        let amount = |value: f64| {
            if t.valued == 0 {
                "-".to_owned()
            } else {
                format!("{value:.2}")
            }
        };
        for (index, (label, value)) in [
            ("Trades", t.count.to_string()),
            ("Earned", amount(t.earned)),
            ("Spent", amount(t.spent)),
            ("Net", amount(t.earned - t.spent)),
        ]
        .into_iter()
        .enumerate()
        {
            let start = index as f32 / 4.;
            self.label(
                p,
                cell(row(1, 22), start, start + 0.25),
                label,
                12. * s,
                ACCENT,
                false,
            );
            self.label(
                p,
                cell(row(23, 22), start, start + 0.25),
                &value,
                13. * s,
                INK,
                false,
            );
        }
        let coverage = format!(
            "{}/{} valued{}{}",
            t.valued,
            t.count,
            if ledger.loading() {
                "  /  Updating rates"
            } else {
                ""
            },
            if ledger.league.is_empty() {
                String::new()
            } else {
                format!("  /  {}", ledger.league)
            }
        );
        self.label(p, row(46, 24), &coverage, 12. * s, MUTED, false);
        fill(p, row(72, 1), BORDER);
        let pages = ledger.history.len().div_ceil(PAGE);
        let page = page.min(pages - 1);
        for (index, trade) in ledger
            .history
            .iter()
            .skip(page * PAGE)
            .take(PAGE)
            .enumerate()
        {
            let line = row(74 + index as u32 * 28, 28);
            if index % 2 == 0 {
                fill(p, line, rgba(28, 27, 23, 255));
            }
            self.label(
                p,
                cell(line, 0., 0.14),
                if trade.sale { "Sold" } else { "Bought" },
                12. * s,
                ACCENT,
                true,
            );
            self.label(p, cell(line, 0.14, 0.64), &trade.item, 12. * s, INK, true);
            self.label(
                p,
                cell(line, 0.64, 1.),
                trade.price.as_deref().unwrap_or("-"),
                12. * s,
                INK,
                true,
            );
        }
        let footer = if t.count > ledger.history.len() {
            format!("Latest {} trades", ledger.history.len())
        } else {
            "Newest first".into()
        };
        self.history_pages(
            p,
            i,
            row(188, 32),
            RecapPage::Trades,
            page,
            pages,
            &footer,
            s,
        );
    }

    fn paint_visits(
        &mut self,
        p: &mut Canvas,
        i: &Interaction,
        recap: &crate::presentation::progress::Recap,
        page: usize,
        body: Rect,
        s: f32,
    ) {
        let Some(activity) = recap.activity.as_ref() else {
            self.label(p, body, "Area history unavailable", 14. * s, MUTED, false);
            return;
        };
        if activity.recent.is_empty() {
            self.label(p, body, "No completed visits yet", 14. * s, MUTED, false);
            return;
        }
        let row = |top, height| Rect {
            y: body.y + px(top, s),
            height: px(height, s),
            ..body
        };
        let pages = activity.recent.len().div_ceil(PAGE);
        let page = page.min(pages - 1);
        let start = page * PAGE;
        let n = activity.recent.len().min(start + PAGE);
        let columns = [0., 0.33, 0.51, 0.71, 0.87, 1.];
        let column = |r, k: usize| cell(r, columns[k], columns[k + 1]);
        for (idx, title) in ["Area", "Time", "Net XP", "Gold", "Deaths"]
            .into_iter()
            .enumerate()
        {
            self.label(p, column(row(8, 26), idx), title, 12. * s, ACCENT, idx == 0);
        }
        fill(p, row(35, 1), BORDER);
        for (j, v) in activity.recent[start..n].iter().enumerate() {
            let line = row(37 + j as u32 * 34, 34);
            if j % 2 == 0 {
                fill(p, line, rgba(28, 27, 23, 255));
            }
            self.label(
                p,
                column(line, 0),
                v.name.as_deref().unwrap_or("-"),
                12. * s,
                INK,
                true,
            );
            for (idx, value) in [
                duration(v.elapsed_seconds),
                signed(v.net_xp),
                signed(v.net_gold),
                count(v.deaths),
            ]
            .into_iter()
            .enumerate()
            {
                self.label(p, column(line, idx + 1), &value, 12. * s, INK, false);
            }
        }
        let count = activity.completed.unwrap_or(activity.recent.len() as u64);
        self.history_pages(
            p,
            i,
            row(188, 32),
            RecapPage::Areas,
            page,
            pages,
            &format!("{count} visits total"),
            s,
        );
    }

    #[allow(clippy::too_many_arguments)]
    fn history_pages(
        &mut self,
        p: &mut Canvas,
        i: &Interaction,
        footer: Rect,
        destination: fn(usize) -> RecapPage,
        page: usize,
        pages: usize,
        caption: &str,
        s: f32,
    ) {
        if page > 0 {
            self.button(
                p,
                cell(footer, 0., 0.23),
                Target::RecapPage(destination(page - 1)),
                "Newer",
                i,
                s,
            );
        }
        self.label(
            p,
            cell(footer, 0.23, 0.77),
            &format!("Page {} of {pages}   /   {caption}", page + 1),
            12. * s,
            MUTED,
            false,
        );
        if page + 1 < pages {
            self.button(
                p,
                cell(footer, 0.77, 1.),
                Target::RecapPage(destination(page + 1)),
                "Older",
                i,
                s,
            );
        }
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
