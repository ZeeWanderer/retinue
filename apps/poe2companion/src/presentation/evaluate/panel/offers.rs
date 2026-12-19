use super::*;
mod replies;
mod window;
use crate::domain::client_log::State;
use crate::domain::offers::replies::Quick;
use crate::presentation::offers::replies::Action as ReplyAction;
use crate::presentation::offers::window::{Change, Placement};
use crate::presentation::offers::{Action, Command, Inbox, List, Outcome};

pub(super) const WIDTH: u32 = 410;
pub(super) const ROWS: usize = 13;
const HERE: [u8; 4] = rgba(149, 213, 141, 255);

// The keyboard/mouse stash grid uses the game's viewport height and half-pixel
// cell pitch, independently of the companion's text and panel scale.
fn stash_cell(size: (u32, u32), entry: &crate::presentation::offers::Entry) -> Option<Rect> {
    let location = entry.offer.location.as_ref()?;
    let cells = if entry.grid.quad { 24 } else { 12 };
    if !(1..=cells).contains(&location.column) || !(1..=cells).contains(&location.row) {
        return None;
    }
    let (w, h) = (size.0 as f32, size.1 as f32);
    let pane = (h * 8. / 13.).round();
    let mut pitch = (pane / 12.).floor();
    if pitch < 1. || pane > w {
        return None;
    }
    // Find the grid which leaves the same side gutters as the game.
    for candidate in (1..=(pitch * 2.) as u32).rev() {
        let width = candidate as f32 * 0.5;
        let ratio = pane / width;
        if (12.5..=12.8).contains(&ratio) {
            pitch = width;
            break;
        }
        if ratio > 13. {
            break;
        }
    }
    let left = ((w - h * 2.4) * 0.5).max(0.).round() + (pane - pitch * 12.) * 0.5;
    let top = (h / if entry.grid.folder { 6.835 } else { 9.152 }).round();
    let step = pitch * 12. / cells as f32;
    let x = left + (location.column - 1) as f32 * step;
    let y = top + (location.row - 1) as f32 * step;
    Some(Rect {
        x: x.round() as u32,
        y: y.round() as u32,
        width: step.round() as u32,
        height: step.round() as u32,
    })
}

impl PanelArtwork {
    pub(crate) fn grab_offer_window(
        &self,
        input: &mut Interaction,
        pos: (f64, f64),
        gate: &retinue_client::reload::Gate,
    ) {
        input.offer_drag = self.offer_placement.and_then(|p| p.grab(pos, gate));
    }

    pub fn scroll_offers(&self, input: &mut Interaction, inbox: &mut Inbox, amount: f64) -> bool {
        let Some((list, mut start, max)) = self.offer_window else {
            return false;
        };
        if inbox.alert_list() != Some(list) || inbox.folded {
            return false;
        }
        let entries = inbox.entries(list).rev();
        if let Some(i) = entries
            .clone()
            .position(|e| Some(e.id) == inbox.first_visible)
        {
            start = i;
        }
        if !Self::wheel_offset(
            &mut input.wheel,
            Target::Offer(Action::Direction(list)),
            &mut start,
            max,
            if inbox.options.window.bottom_up {
                -amount
            } else {
                amount
            },
        ) {
            return false;
        }
        let first = entries.into_iter().nth(start).map(|e| e.id);
        inbox.first_visible = first;
        true
    }

    pub(super) fn paint_offer_alert(
        &mut self,
        p: &mut Recording,
        input: &Interaction,
        inbox: &Inbox,
        size: (u32, u32),
        s: f32,
    ) -> Option<Rect> {
        let mut window = inbox.options.window;
        if let Some(pos) = input.offer_drag.as_ref().and_then(|drag| drag.pending) {
            window.position = Some(pos);
        }
        let current = inbox.focused();
        let list = inbox.alert_list().unwrap_or(List::Incoming);
        let expanded = inbox.stash_open || inbox.town || !inbox.options.collapse;
        let incoming = inbox.entries(List::Incoming).count();
        let outgoing = inbox.entries(List::Outgoing).count();
        let count = incoming + outgoing;
        let show_search = inbox.stash_open && list == List::Incoming;
        let tabs = !window.compact || (incoming > 0 && outgoing > 0);
        let head = if tabs { 60 } else { 28 };
        let detail_height = if window.compact { 46 } else { 56 };
        let info_height = if window.compact && !show_search {
            0
        } else {
            16
        };
        let row_height = detail_height
            + if expanded {
                info_height + 30 + if show_search { 26 } else { 0 }
            } else {
                0
            };
        let located = inbox.located();
        let footer = if located.is_some() { 28 } else { 0 };
        let total = inbox.entries(list).count();
        let limit = size.1 * u32::from(window.height.clamp(30, 100)) / 100;
        let mut rows = total.min(1);
        while rows < total && px(head + row_height * (rows as u32 + 1) + footer, s) <= limit {
            rows += 1;
        }
        let at = inbox
            .entries(list)
            .rev()
            .position(|e| current.is_some_and(|c| c.id == e.id))
            .unwrap_or_default();
        let start = inbox
            .entries(list)
            .rev()
            .position(|e| Some(e.id) == inbox.first_visible)
            .unwrap_or_else(|| (at + 1).saturating_sub(rows))
            .min(total - rows);

        // Keep the right inventory column clear; on ultrawide screens the game
        // centers its UI within a maximum 2.4:1 play area.
        let width = px(322, s).min(size.0);
        let right = size.0 - size.0.saturating_sub(size.1 * 12 / 5) / 2;
        let occupied = if input.hud.mini.is_some() {
            px(231, s)
        } else if input.hud.gear {
            px(44, s)
        } else {
            0
        };
        let x = right
            .saturating_sub((size.1 * 8 + 6) / 13 + width)
            .min(size.0.saturating_sub(occupied + width));
        let title_only = inbox.folded || total == 0;
        let height = if title_only {
            28
        } else {
            head + row_height * rows as u32 + footer
        };
        let placement = Placement::new(window, size, x, width, px(height, s));
        let rect = placement.rect;
        self.offer_placement = (!window.pinned).then_some(placement);
        p.section(Key::new("poe.trade-alert", 0), rect);
        let alpha = if expanded {
            228
        } else {
            (window.opacity.clamp(30, 100) as u32 * 255 / 100) as u8
        };
        fill(p, rect, rgba(17, 17, 14, alpha));
        let band = |y, h| Rect {
            x: rect.x,
            y: rect.y + px(y, s),
            width,
            height: px(y + h, s) - px(y, s),
        };
        let from_edge = |start, h| {
            if window.bottom_up {
                height - start - h
            } else {
                start
            }
        };
        let title = band(from_edge(0, 28), 28);
        fill(p, title, rgba(22, 21, 18, 255));
        self.icon_button(
            p,
            cell(title, 0., 0.10),
            Target::Offer(Action::Fold),
            if inbox.folded {
                Icon::Plus
            } else {
                Icon::Minus
            },
            input,
            s,
        );
        let caption = cell(title, 0.10, 0.72);
        if !window.pinned {
            self.hits.push(Hit {
                target: Target::Offer(Action::Drag),
                rect: caption,
            });
        }
        let heading = match current {
            Some(c) if !(start..start + rows).contains(&at) => {
                format!("Selected: {}", c.offer.player)
            }
            _ => format!("PoE2 - Trade ({count})"),
        };
        self.label(p, caption, &heading, 12. * s, MUTED, false);
        self.button(
            p,
            cell(title, 0.72, 0.90),
            Target::Offer(Action::Window(Change::Pin)),
            if window.pinned { "Unpin" } else { "Pin" },
            input,
            s,
        );
        self.icon_button(
            p,
            cell(title, 0.90, 1.),
            Target::Offer(Action::Manage),
            Icon::Settings,
            input,
            s,
        );
        if title_only {
            return Some(rect);
        }
        if tabs {
            for (dir, name, n, start) in [
                (List::Incoming, "Incoming", incoming, 0.),
                (List::Outgoing, "Outgoing", outgoing, 0.5),
            ] {
                let tab = cell(band(from_edge(28, 32), 32), start, start + 0.5);
                let target = Target::Offer(Action::Direction(dir));
                if n > 0 {
                    self.hits.push(Hit { target, rect: tab });
                }
                if list == dir || input.hover == Some(target) {
                    fill(p, tab, BORDER);
                }
                self.label(
                    p,
                    tab,
                    &format!("{name} ({n})"),
                    13. * s,
                    if list == dir { ACCENT } else { MUTED },
                    false,
                );
            }
        }
        self.offer_window = Some((list, start, total - rows));
        for (index, entry) in inbox.entries(list).rev().skip(start).take(rows).enumerate() {
            let top = from_edge(head + row_height * index as u32, row_height);
            let base = band(top, row_height);
            let id = entry.id;
            let target = Target::Offer(Action::Open(id));
            let detail = band(top, detail_height);
            self.hits.push(Hit {
                target,
                rect: detail,
            });
            if input.hover == Some(target) {
                fill(p, detail, rgba(39, 37, 31, 255));
            }
            let header = band(top, if window.compact { 21 } else { 24 });
            let color = if entry.here { HERE } else { MUTED };
            self.label(
                p,
                cell(header, 0., 0.72),
                &entry.offer.player,
                12. * s,
                color,
                true,
            );
            let age = if entry.here {
                "In Area".into()
            } else {
                inbox.age(entry)
            };
            self.label(p, cell(header, 0.72, 1.), &age, 12. * s, color, false);
            let item = if window.compact {
                band(top + 21, 25)
            } else {
                band(top + 24, 30)
            };
            let item_cell = cell(item, 0., 0.56);
            let name = &entry.offer.item;
            let mut short;
            let title = if let Some((base, tier)) = name.rsplit_once(" (Tier ") {
                let suffix = format!(" (Tier {tier}");
                let space = item_cell.width.saturating_sub(
                    px(12, s) + text_width(&self.ui, &suffix, 13. * s).ceil() as u32,
                );
                short = elide(&self.ui, base, 13. * s, space);
                short.push_str(&suffix);
                short.as_str()
            } else {
                name.as_str()
            };
            self.label(p, item_cell, title, 13. * s, INK, true);
            self.label(p, cell(item, 0.55, 0.64), "⇄", 13. * s, MUTED, false);
            self.label(
                p,
                cell(item, 0.63, 1.),
                entry.offer.price.as_deref().unwrap_or("Unpriced"),
                13. * s,
                ACCENT,
                false,
            );
            if expanded {
                let info = band(top + detail_height, info_height);
                if info_height > 0
                    && let Some(stash) = &entry.offer.location
                {
                    self.label(
                        p,
                        info,
                        &format!(
                            "{}  ·  Column {}  ·  Row {}",
                            stash.tab, stash.column, stash.row
                        ),
                        11. * s,
                        MUTED,
                        true,
                    );
                }
                if show_search {
                    let bar = band(top + detail_height + info_height, 26);
                    let start = if entry.offer.location.is_some() {
                        self.button(
                            p,
                            cell(bar, 0., 0.33),
                            Target::Offer(Action::Locate(id)),
                            if located.is_some_and(|e| e.id == id) {
                                "Hide marker"
                            } else {
                                "Locate"
                            },
                            input,
                            s,
                        );
                        0.33
                    } else {
                        0.
                    };
                    if let Some(query) = &entry.query {
                        let mid = (start + 1.) / 2.;
                        for (area, cmd, label) in [
                            (cell(bar, start, mid), Command::StashItem, "Copy item"),
                            (cell(bar, mid, 1.), Command::StashType, "Copy type"),
                        ] {
                            if cmd == Command::StashType && query.base.is_none() {
                                self.label(p, area, "Type unavailable", 11. * s, MUTED, false);
                                continue;
                            }
                            self.button(
                                p,
                                area,
                                Target::Offer(Action::Copy(id, cmd)),
                                if inbox.copied == Some((id, cmd)) {
                                    "Copied"
                                } else {
                                    label
                                },
                                input,
                                s,
                            );
                        }
                    }
                }
                let commands = band(top + row_height - 30, 30);
                let (first, label) = if entry.offer.incoming {
                    (Command::Invite, "Invite")
                } else {
                    (Command::Visit, "Hideout")
                };
                for (index, (action, label)) in [
                    (Action::Copy(id, first), label),
                    (Action::Copy(id, Command::Reply), "Whisper"),
                    (Action::Copy(id, Command::Trade), "Trade"),
                    (Action::Finish(id), "Done"),
                    (Action::Dismiss(id), "Dismiss"),
                ]
                .into_iter()
                .enumerate()
                {
                    let left = index as f32 / 5.;
                    let copied = matches!(action,Action::Copy(id,c) if inbox.copied==Some((id,c)));
                    self.button(
                        p,
                        cell(commands, left, left + 0.2),
                        Target::Offer(action),
                        if copied { "Copied" } else { label },
                        input,
                        s,
                    );
                }
            }
            fill(
                p,
                Rect {
                    height: u(s),
                    ..base
                },
                BORDER,
            );
            if current.is_some_and(|c| c.id == id) {
                fill(
                    p,
                    Rect {
                        width: px(2, s),
                        ..base
                    },
                    ACCENT,
                );
            }
        }
        if let Some(entry) = located {
            let row = band(from_edge(head + row_height * rows as u32, footer), footer);
            let id = entry.id;
            if let Some(loc) = &entry.offer.location {
                self.label(p, cell(row, 0., 0.33), &loc.tab, 12. * s, MUTED, true);
            }
            self.button(
                p,
                cell(row, 0.33, 0.66),
                Target::Offer(Action::Folder(id)),
                if entry.grid.folder {
                    "In folder"
                } else {
                    "No folder"
                },
                input,
                s,
            );
            self.button(
                p,
                cell(row, 0.66, 1.),
                Target::Offer(Action::Quad(id)),
                if entry.grid.quad { "Quad" } else { "Standard" },
                input,
                s,
            );
        }
        if total > rows {
            let track = band(
                from_edge(head, row_height * rows as u32),
                row_height * rows as u32,
            );
            let height = track.height;
            let offset = if window.bottom_up {
                total - rows - start
            } else {
                start
            };
            let stripe = px(2, s).max(1).min(rect.width);
            fill(
                p,
                Rect {
                    x: rect.x + rect.width - stripe,
                    y: track.y + height * offset as u32 / total as u32,
                    width: stripe,
                    height: height * rows as u32 / total as u32,
                },
                MUTED,
            );
        }
        let mut bounds = rect;
        if let Some(menu) = self.whisper_menu(input, inbox, rect, 0, size.1, s) {
            p.section(Key::new("poe.trade-replies", 0), menu.bounds);
            menu.paint(self, p, input, inbox, s);
            bounds = bounds.union(menu.bounds);
        }
        if let Some(entry) = located
            && let Some(marker) = stash_cell(size, entry)
        {
            let stroke = (marker.width / 16).max(1);
            p.section(Key::new("poe.trade-locator", 0), marker);
            p.outline(marker, 0, stroke, HERE);
            return Some(bounds.union(marker));
        }
        Some(bounds)
    }

    pub(super) fn paint_offers(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        input: &Interaction,
        inbox: &Inbox,
        s: f32,
    ) {
        if let Some(editor) = &input.replies {
            self.paint_replies(p, rect, input, inbox, editor, s);
            return;
        }
        if input.offer_layout {
            self.paint_offer_layout(p, rect, input, inbox, s);
            return;
        }
        let row = |n: u32| Rect {
            x: rect.x + px(6, s),
            y: rect.y + px(4 + n * 30, s),
            width: rect.width.saturating_sub(px(12, s)),
            height: px(30, s),
        };
        let mut title = row(0);
        if inbox.options.enabled {
            title = cell(row(0), 0., 0.36);
            self.button(
                p,
                cell(row(0), 0.36, 1.),
                Target::Offer(Action::TogglePartyCopy),
                if inbox.options.copy_party_on_done {
                    "Copy party command on Done: on"
                } else {
                    "Copy party command on Done: off"
                },
                input,
                s,
            );
        }
        let (status, font_size) = match (inbox.options.enabled, inbox.state) {
            (true, None) => ("Waiting for game", 12.),
            (true, Some(State::Missing)) => ("Log not found", 12.),
            (true, Some(State::Unreadable)) => ("Cannot read log", 12.),
            _ => ("Trade offers", 16.),
        };
        self.item_label(p, title, status, font_size * s, ACCENT);
        let footer = row(12);
        self.button(
            p,
            cell(footer, 0., 0.16),
            Target::Menu(Menu::Settings),
            "Back",
            input,
            s,
        );
        self.button(
            p,
            cell(footer, 0.16, 0.52),
            Target::Offer(Action::Toggle),
            if inbox.options.enabled {
                "Stop listening"
            } else {
                "Listen for offers"
            },
            input,
            s,
        );
        self.button(
            p,
            cell(footer, 0.52, 0.75),
            Target::Offer(Action::Replies(ReplyAction::Open)),
            "Replies",
            input,
            s,
        );
        self.button(
            p,
            cell(footer, 0.75, 1.),
            Target::Offer(Action::Layout),
            "Window",
            input,
            s,
        );
        if let Some(error) = &inbox.error {
            self.label(p, row(10), error, 12. * s, ACCENT, false);
        }
        if !inbox.options.enabled {
            for (idx, line) in [
                "Show new trade whispers and trader arrivals",
                "from the game’s local client log.",
                "Offers stay in memory until you stop listening,",
                "change characters or exit the companion.",
            ]
            .iter()
            .enumerate()
            {
                self.label(
                    p,
                    row(2 + idx as u32 + u32::from(idx >= 2)),
                    line,
                    13. * s,
                    if idx < 2 { INK } else { MUTED },
                    false,
                );
            }
            return;
        }
        if inbox.error.is_none() {
            self.button(
                p,
                cell(row(10), 0., 0.5),
                Target::Offer(Action::ToggleOutgoing),
                if inbox.options.outgoing {
                    "Outgoing: on"
                } else {
                    "Outgoing: off"
                },
                input,
                s,
            );
            self.button(
                p,
                cell(row(10), 0.5, 1.),
                Target::Offer(Action::ToggleCollapse),
                if inbox.options.collapse {
                    "In combat: compact"
                } else {
                    "In combat: expanded"
                },
                input,
                s,
            );
        }
        for (start, title, volume, action) in [
            (
                0.,
                "Offer sound",
                inbox.options.request_volume,
                Action::RequestVolume,
            ),
            (
                0.5,
                "Arrival sound",
                inbox.options.arrival_volume,
                Action::ArrivalVolume,
            ),
        ] {
            let level = if volume == 0 {
                "off".to_string()
            } else {
                format!("{}%", volume.min(100))
            };
            self.button(
                p,
                cell(row(11), start, start + 0.5),
                Target::Offer(action),
                &format!("{title}: {level}"),
                input,
                s,
            );
        }
        let active = inbox.tab();
        for (idx, (list, title)) in [
            (List::Incoming, "Incoming"),
            (List::Outgoing, "Outgoing"),
            (List::History, "History"),
        ]
        .into_iter()
        .enumerate()
        {
            let button = cell(row(1), idx as f32 / 3., (idx + 1) as f32 / 3.);
            self.button(
                p,
                button,
                Target::Offer(Action::Tab(list)),
                &format!("{title} ({})", inbox.entries(list).count()),
                input,
                s,
            );
            if active == list {
                frame(p, button.inset(px(2, s)), ACCENT, u(s));
            }
        }
        let Some(selected) = inbox.selected() else {
            self.label(
                p,
                row(4),
                match active {
                    List::Incoming => "No incoming offers",
                    List::Outgoing if !inbox.options.outgoing => "Outgoing offers are off",
                    List::Outgoing => "No outgoing offers",
                    List::History => "No previous offers",
                },
                14. * s,
                MUTED,
                false,
            );
            return;
        };
        let id = selected.id;
        let offer = &selected.offer;
        let mut previous = None;
        let mut entries = inbox.entries(active);
        for e in entries.by_ref() {
            if e.id == id {
                break;
            }
            previous = Some(e.id);
        }
        if let Some(newer) = previous {
            self.button(
                p,
                cell(row(2), 0., 0.19),
                Target::Offer(Action::Select(newer)),
                "Newer",
                input,
                s,
            );
        }
        if let Some(older) = entries.next() {
            self.button(
                p,
                cell(row(2), 0.81, 1.),
                Target::Offer(Action::Select(older.id)),
                "Older",
                input,
                s,
            );
        }
        let player = format!(
            "{} {}{}",
            if offer.incoming { "From" } else { "To" },
            offer.player,
            if selected.here { " · Here" } else { "" }
        );
        self.label(
            p,
            cell(row(2), 0.19, 0.81),
            &player,
            14. * s,
            if selected.here { HERE } else { ACCENT },
            false,
        );
        for (n, (title, value)) in [
            ("Item", offer.item.as_str()),
            ("Price", offer.price.as_deref().unwrap_or("Unpriced")),
            ("League", offer.league.as_str()),
        ]
        .into_iter()
        .enumerate()
        {
            let line = row(n as u32 + 3);
            self.label(p, cell(line, 0., 0.19), title, 13. * s, MUTED, true);
            self.label(p, cell(line, 0.19, 1.), value, 13. * s, INK, true);
        }
        if let Some(loc) = &offer.location {
            self.label(p, cell(row(6), 0., 0.19), "Stash", 13. * s, MUTED, true);
            self.label(p, cell(row(6), 0.19, 0.61), &loc.tab, 13. * s, INK, true);
            self.label(
                p,
                cell(row(6), 0.61, 1.),
                &format!("Column {} · Row {}", loc.column, loc.row),
                12. * s,
                ACCENT,
                false,
            );
        }
        if let Some(outcome) = selected.outcome {
            self.label(
                p,
                row(7),
                if outcome == Outcome::Finished {
                    "Completed"
                } else {
                    "Dismissed"
                },
                13. * s,
                ACCENT,
                false,
            );
            let mut clear = cell(row(8), 0.25, 0.75);
            if outcome == Outcome::Finished {
                self.button(
                    p,
                    cell(row(8), 0., 0.5),
                    Target::Offer(Action::Copy(id, Command::Party)),
                    if inbox.copied == Some((id, Command::Party)) {
                        "Copied"
                    } else if offer.incoming {
                        "Copy /kick"
                    } else {
                        "Copy /leave"
                    },
                    input,
                    s,
                );
                clear = cell(row(8), 0.5, 1.);
            }
            self.button(
                p,
                clear,
                Target::Offer(Action::ClearHistory),
                "Clear history",
                input,
                s,
            );
            return;
        }
        let mut buttons = [
            (Command::Invite, "Invite"),
            (Command::Trade, "Trade"),
            (Command::Reply, "Whisper"),
            (Command::Who, "Whois"),
            (Command::Quick(Quick::Wait), "Wait"),
            (Command::Quick(Quick::Interested), "Interested?"),
            (Command::Quick(Quick::Sold), "Sold"),
            (Command::Quick(Quick::Thanks), "Thanks"),
        ];
        if !offer.incoming {
            buttons[4] = (Command::Visit, "Hideout");
            buttons[5] = (Command::Resend, "Resend");
            buttons[6] = (Command::Ignore, "Ignore");
        }
        for (idx, (cmd, label)) in buttons.into_iter().enumerate() {
            let x = (idx % 4) as f32 / 4.;
            self.button(
                p,
                cell(row(7 + (idx / 4) as u32), x, x + 0.25),
                Target::Offer(Action::Copy(id, cmd)),
                if inbox.copied == Some((id, cmd)) {
                    "Copied"
                } else {
                    label
                },
                input,
                s,
            );
        }
        self.label(
            p,
            cell(row(9), 0., 0.50),
            if !inbox.options.copy_party_on_done {
                "Copies to clipboard"
            } else if offer.incoming {
                "Done copies /kick"
            } else {
                "Done copies /leave"
            },
            12. * s,
            MUTED,
            true,
        );
        self.button(
            p,
            cell(row(9), 0.50, 0.75),
            Target::Offer(Action::Finish(id)),
            "Mark done",
            input,
            s,
        );
        self.button(
            p,
            cell(row(9), 0.75, 1.),
            Target::Offer(Action::Dismiss(id)),
            "Dismiss",
            input,
            s,
        );
        if let Some(menu) = self.whisper_menu(input, inbox, rect, rect.y, rect.y + rect.height, s) {
            menu.paint(self, p, input, inbox, s);
        }
    }
}
