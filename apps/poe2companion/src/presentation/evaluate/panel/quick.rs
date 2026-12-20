use super::*;
use crate::presentation::progress::{Line, Mini};
use retinue_client::reload::Gate;
use retinue_ui::{
    Bounds,
    motion::Presented,
    transition::{Animation, Tween},
};
use std::time::{Duration, Instant};

pub(super) const GENERAL_ROWS: usize = 11;
const XP: Key = Key::new("poe.progress", 0);
const GEAR: Key = Key::new("poe.launcher", 0);

#[derive(Default, Debug, PartialEq)]
pub(in crate::presentation) struct Hud {
    pub line: Option<Line>,
    pub mini: Option<Mini>,
    pub afk_full: Option<crate::presentation::progress::Recap>,
    pub closing: Option<u8>,
    pub gear: bool,
    pub offers: bool,
    pub listings: bool,
    pub tip: Option<crate::presentation::tutorial::Hint>,
}

pub(super) struct HudMotion {
    xp: Tween<f32>,
    gear: Tween<f32>,
    sampled: Instant,
    next: Option<Instant>,
}

impl Hud {
    pub fn visible(&self) -> bool {
        self.afk_full.is_some()
            || self.tip.is_some()
            || self.gear
            || self.offers
            || self.listings
            || self.line.is_some()
            || self.mini.is_some()
    }
}

impl Interaction {
    // Resolve visibility before the host decides whether to map the surface.
    // Only uninterrupted gameplay can own a fade, never a focus change.
    pub(in crate::presentation) fn update_game_hud(
        &mut self,
        hud: Hud,
        in_game: bool,
        now: Instant,
    ) -> bool {
        if !in_game {
            let was_moving = self.hud_deadline().is_some();
            self.hud_motion = None;
            return self.update_hud(hud) || was_moving;
        }
        let xp = f32::from(hud.line.is_some());
        let gear = f32::from(hud.gear);
        let motion = self.hud_motion.get_or_insert_with(|| HudMotion {
            xp: Tween::new(xp),
            gear: Tween::new(gear),
            sampled: now,
            next: None,
        });
        let due = motion.next.is_some_and(|at| now >= at);
        if due || xp != *motion.xp.target() || gear != *motion.gear.target() {
            let fade = Animation::new(Duration::from_millis(150));
            motion.xp.set(xp, now, fade);
            motion.gear.set(gear, now, fade);
            motion.sampled = now;
            motion.next = [&mut motion.xp, &mut motion.gear]
                .into_iter()
                .filter_map(|alpha| {
                    alpha.advance(now);
                    alpha.deadline(now, Duration::from_millis(16))
                })
                .min();
        }
        self.update_hud(hud) || due
    }

    pub(in crate::presentation) fn hud_deadline(&self) -> Option<Instant> {
        self.hud_motion.as_ref()?.next
    }

    pub(in crate::presentation) fn hud_visible(&self) -> bool {
        self.hud.visible() || self.hud_deadline().is_some()
    }

    fn hud_section(&self, key: Key, size: (u32, u32)) -> Option<Presented> {
        let (live, alpha) = match key {
            XP => (
                self.hud.line.is_some(),
                self.hud_motion.as_ref().map(|m| m.xp.value(m.sampled)),
            ),
            GEAR => (
                self.hud.gear,
                self.hud_motion.as_ref().map(|m| m.gear.value(m.sampled)),
            ),
            _ => unreachable!(),
        };
        let opacity = (255. * alpha.unwrap_or(f32::from(live))).round() as u8;
        let output = Bounds::new(0., 0., size.0 as f32, size.1 as f32);
        (live || opacity > 0).then_some(Presented {
            key,
            parent: None,
            bounds: output,
            clip: output,
            opacity,
            live,
        })
    }

    pub(crate) fn item_notice(&mut self, miss: crate::domain::trade::ItemMiss) {
        use crate::domain::trade::ItemMiss;
        let message = match miss {
            ItemMiss::Empty => "Hover an item and press the shortcut again",
            ItemMiss::Unrecognized => "Item text not recognized. Check the game language",
        };
        self.notice = Some((
            message.into(),
            std::time::Instant::now() + std::time::Duration::from_secs(5),
        ));
    }

    pub(crate) fn expire_notice(&mut self, now: std::time::Instant, idle_in_game: bool) -> bool {
        if self
            .notice
            .as_ref()
            .is_some_and(|(_, until)| !idle_in_game || now >= *until)
        {
            self.notice = None;
            return true;
        }
        false
    }

    pub fn from_settings(preferences: &crate::domain::preferences::Preferences) -> Self {
        Self {
            show_xp: preferences.show_xp,
            show_mini: preferences.show_mini,
            show_tips: preferences.tips.is_some(),
            corner_button: preferences.corner_button,
            keys: preferences.keys,
            ..Self::default()
        }
    }

    pub fn open_settings(&mut self, gate: &Gate) -> bool {
        let Some(hold) = gate.try_interaction() else {
            return false;
        };
        *self = Self {
            settings: Some(hold),
            show_xp: self.show_xp,
            show_mini: self.show_mini,
            show_tips: self.show_tips,
            corner_button: self.corner_button,
            keys: self.keys,
            ..Self::default()
        };
        true
    }

    pub(in crate::presentation) fn update_hud(&mut self, next: Hud) -> bool {
        if self.hud == next {
            return false;
        }
        self.hud = next;
        true
    }
}

impl PanelArtwork {
    pub(super) fn record_quick(
        &mut self,
        frame: Frame,
        input: &Interaction,
        model: &EvaluateModel,
    ) -> LayeredDrawing {
        let size = frame.size;
        let (min_width, min_height) = if input.notes.is_some() || input.presets.is_some() {
            (552., 460.)
        } else if input.keymap.is_some() {
            (466., 397.)
        } else if input.profiles.is_some() {
            (552., 536.)
        } else if input.market.is_some() {
            (480., 440.)
        } else if input.menu == Some(Menu::Session) {
            (recap::WIDTH as f32 + 20., 356.)
        } else if input.menu == Some(Menu::Offers) {
            (offers::WIDTH as f32 + 20., 30. * offers::ROWS as f32 + 52.)
        } else if input.hud.afk_full.is_some() {
            (
                if input.hud.offers || input.hud.listings {
                    1100.
                } else {
                    490.
                },
                360.,
            )
        } else if input.hud.offers && input.hud.mini.is_some() {
            (560., 240.)
        } else if input.menu == Some(Menu::Waystones) {
            (
                warning_settings::WIDTH as f32 + 20.,
                30. * warning_settings::ROWS as f32 + 52.,
            )
        } else {
            (372., 30. * (GENERAL_ROWS + 1) as f32 + 52.)
        };
        let s = frame
            .scale
            .min(size.0 as f32 / min_width)
            .min(size.1 as f32 / min_height);
        self.start_artwork(s);
        let mut p = Recording::new(size);
        if let Some(wheel) = input.radial.as_deref() {
            self.paint_wheel(&mut p, wheel, size, s);
        } else if let Some(editor) = input.keymap.as_deref() {
            self.paint_keymap(&mut p, input, editor, size, s);
        } else if let Some(editor) = input.presets.as_deref() {
            self.paint_presets(&mut p, input, editor, size, s);
        } else if let Some(notes) = input.notes.as_deref() {
            self.paint_notes(&mut p, input, notes, size, s);
        } else if let Some(editor) = input.profiles.as_deref() {
            self.paint_profiles(&mut p, input, editor, size, s);
        } else if let Some(market) = input.market.as_deref() {
            self.paint_market(&mut p, input, market, model, size, s);
        } else if input.settings.is_some() {
            self.paint_settings_window(&mut p, input, model, size, s, frame.zoom);
        } else {
            if let Some(node) = input.hud_section(XP, size) {
                p.presented_section(XP, node, 1., |p, _, _| {
                    if let Some(line) = input.hud.line {
                        self.bounds = line.draw(p, size, s, &self.ui_semibold);
                    }
                });
            }
            let mini = input.hud.mini.as_ref().map(|page| {
                let rect = self.paint_mini(&mut p, size, page, input.hud.closing, s);
                self.bounds = if input.hud.line.is_some() {
                    self.bounds.union(rect)
                } else {
                    rect
                };
                rect
            });
            if let Some(node) = input.hud_section(GEAR, size) {
                p.presented_section(GEAR, node, 1., |p, _, hit| {
                    let side = px(28, s);
                    let rect = Rect {
                        x: size.0.saturating_sub(side + px(8, s)),
                        y: px(8, s),
                        width: side,
                        height: side,
                    };
                    let active = input.hover == Some(Target::OpenSettings);
                    p.fill(
                        rect,
                        px(3, s),
                        rgba(22, 21, 18, if active { 240 } else { 128 }),
                    );
                    if !hit.is_empty() {
                        self.icon_button(p, rect, Target::OpenSettings, Icon::Settings, input, s);
                    }
                    self.bounds = if input.hud.line.is_some() || input.hud.mini.is_some() {
                        self.bounds.union(rect)
                    } else {
                        rect
                    };
                });
            }
            let offers = if input.hud.offers {
                self.paint_offer_alert(&mut p, input, &model.offers, size, s)
            } else {
                None
            };
            if let Some(rect) = offers {
                self.bounds = if input.hud.line.is_some() || mini.is_some() || input.hud.gear {
                    self.bounds.union(rect)
                } else {
                    rect
                };
            }
            if let Some(recap) = &input.hud.afk_full {
                let width = px(recap::WIDTH, s);
                let height = px(260, s);
                let x = if offers.is_some() || input.hud.listings {
                    px(10, s)
                } else {
                    size.0.saturating_sub(width) / 2
                };
                let rect = Rect {
                    x,
                    y: size.1.saturating_sub(height) / 2,
                    width,
                    height,
                };
                p.section(Key::new("poe.afk.session", 0), rect);
                p.fill(rect, px(4, s), rgba(17, 17, 14, 232));
                self.paint_summary(&mut p, rect, recap, model.log.current_area(), s);
                self.bounds = if self.bounds.width == 0 {
                    rect
                } else {
                    self.bounds.union(rect)
                };
            }
            if input.hud.listings {
                let right = size
                    .0
                    .min((size.0 + (size.1 as f32 * 2.4) as u32) / 2)
                    .saturating_sub(px(10, s));
                let width = px(266, s).min(right);
                let mut bottom = (size.1 as f32 * 0.7) as u32;
                for (index, notice) in model.live.notices.iter().enumerate() {
                    let rect = Rect {
                        x: right - width,
                        y: bottom.saturating_sub(px(30, s)),
                        width,
                        height: px(30, s),
                    };
                    p.section(Key::new("poe.market.listing", index as u64), rect);
                    p.fill(rect, px(3, s), rgba(17, 17, 14, 232));
                    market::marker(&mut p, rect, notice.color(), s);
                    self.label(
                        &mut p,
                        Rect {
                            x: rect.x + px(8, s),
                            width: rect.width.saturating_sub(px(16, s)),
                            ..rect
                        },
                        &notice.text(),
                        13. * s,
                        ACCENT,
                        false,
                    );
                    self.bounds = if self.bounds.width == 0 {
                        rect
                    } else {
                        self.bounds.union(rect)
                    };
                    bottom = rect.y.saturating_sub(px(4, s));
                }
            }
            if let Some(hint) = input.hud.tip {
                let rect = self.paint_tip(&mut p, hint, input, size, s);
                self.bounds = if self.bounds.width == 0 {
                    rect
                } else {
                    self.bounds.union(rect)
                };
            }
            if let Some((message, _)) = &input.notice {
                let width = (text_width(&self.ui, message, 13. * s).ceil() as u32 + px(32, s))
                    .min(px(480, s))
                    .min(size.0.saturating_sub(px(8, s)));
                let x = (size.0 - width) / 2;
                let y = mini
                    .into_iter()
                    .chain(offers)
                    .filter(|r| x + width + px(8, s) > r.x && x < r.x + r.width)
                    .fold(px(44, s), |y, r| y.max(r.y + r.height + px(8, s)))
                    .min(size.1.saturating_sub(px(31, s)));
                let rect = Rect {
                    x,
                    y,
                    width,
                    height: px(31, s),
                };
                p.section(Key::new("poe.notice", 0), rect);
                p.fill(rect, px(3, s), rgba(17, 17, 14, 232));
                self.label(&mut p, rect, message, 13. * s, ACCENT, false);
                self.bounds = if input.hud.visible() {
                    self.bounds.union(rect)
                } else {
                    rect
                };
            }
        }
        p.finish()
    }

    fn paint_settings_window(
        &mut self,
        p: &mut Recording,
        input: &Interaction,
        model: &EvaluateModel,
        size: (u32, u32),
        s: f32,
        zoom: f32,
    ) {
        let session = input.menu == Some(Menu::Session);
        let offers = input.menu == Some(Menu::Offers);
        let waystones = input.menu == Some(Menu::Waystones);
        let width = px(
            if session {
                recap::WIDTH
            } else if offers {
                offers::WIDTH
            } else if waystones {
                warning_settings::WIDTH
            } else {
                280
            },
            s,
        );
        let title = px(28, s);
        let language = input.menu == Some(Menu::TradeLanguage);
        let rows = if session {
            recap::ROWS
        } else if offers {
            offers::ROWS
        } else if waystones {
            warning_settings::ROWS
        } else if language {
            TradeLanguage::ALL.len()
        } else {
            1 + GENERAL_ROWS
        };
        let height = title + px(30 * rows as u32 + 8, s);
        let (x, y) = input
            .position
            .unwrap_or((size.0.saturating_sub(width + px(8, s)), px(8, s)));
        let panel = Rect {
            x: x.min(size.0.saturating_sub(width)),
            y: y.min(size.1.saturating_sub(height)),
            width,
            height,
        };
        let caption = if language {
            "Trade website"
        } else {
            "Retinue - Settings"
        };
        let body = self.window(p, input, panel, caption, "poe.settings", s);
        if session {
            self.paint_recap(p, body, input, model, s);
        } else if offers {
            self.paint_offers(p, body, input, &model.offers, s);
        } else if waystones {
            self.paint_warning_settings(p, body, input, s);
        } else if language {
            self.paint_choices(p, body, Menu::TradeLanguage, model, input, s);
        } else {
            let row = Rect {
                x: body.x + px(6, s),
                y: body.y + px(4, s),
                width: width - px(12, s),
                height: px(30, s),
            };
            self.paint_general_settings(p, row, 1, model, input, s, zoom);
        }
    }

    pub(super) fn window(
        &mut self,
        p: &mut Recording,
        input: &Interaction,
        panel: Rect,
        label: &str,
        key: &'static str,
        s: f32,
    ) -> Rect {
        let title = px(28, s);
        self.bounds = panel;
        self.panel = panel;
        p.section(Key::new(key, 0), panel);
        let bar = Rect {
            height: title,
            ..panel
        };
        fill(p, bar, rgba(22, 21, 18, 255));
        self.hits.push(Hit {
            target: Target::Drag,
            rect: bar,
        });
        self.label(p, bar, label, 12. * s, MUTED, false);
        self.icon_button(
            p,
            Rect {
                x: bar.x + panel.width - title,
                width: title,
                ..bar
            },
            Target::Close,
            Icon::Close,
            input,
            s,
        );
        let body = Rect {
            y: panel.y + title,
            height: panel.height - title,
            ..panel
        };
        fill(p, body, PANEL);
        frame(p, body, BORDER, u(s));
        body
    }

    pub(super) fn paint_general_settings(
        &mut self,
        p: &mut Canvas,
        row: Rect,
        toggle: u32,
        model: &EvaluateModel,
        interaction: &Interaction,
        s: f32,
        zoom: f32,
    ) {
        self.label(p, cell(row, 0.0, 0.45), "UI scale", 12.0 * s, INK, true);
        self.icon_button(
            p,
            cell(row, 0.48, 0.62),
            Target::ScaleDown,
            Icon::Minus,
            interaction,
            s,
        );
        self.label(
            p,
            cell(row, 0.62, 0.84),
            &format!("{}%", (zoom * 100.0).round()),
            12.0 * s,
            INK,
            false,
        );
        self.icon_button(
            p,
            cell(row, 0.84, 1.0),
            Target::ScaleUp,
            Icon::Plus,
            interaction,
            s,
        );
        let extra = |index| Rect {
            y: row.y + px(30 * index, s),
            ..row
        };

        self.button(
            p,
            extra(toggle),
            Target::ToggleXp,
            if interaction.show_xp {
                "XP per hour: on"
            } else {
                "XP per hour: off"
            },
            interaction,
            s,
        );
        self.button(
            p,
            extra(toggle + 1),
            Target::ToggleCorner,
            if interaction.corner_button {
                "Corner button: on"
            } else {
                "Corner button: off"
            },
            interaction,
            s,
        );
        self.button(
            p,
            extra(toggle + 2),
            Target::Menu(Menu::Session),
            "Session recap",
            interaction,
            s,
        );
        self.button(
            p,
            extra(toggle + 3),
            Target::OpenMarket,
            "Market - Saved searches",
            interaction,
            s,
        );
        self.button(
            p,
            extra(toggle + 4),
            Target::ProfileEditor(super::profiles::Action::Open),
            "Evaluate profiles",
            interaction,
            s,
        );
        self.button(
            p,
            extra(toggle + 5),
            Target::Menu(Menu::Waystones),
            "Waystone warnings",
            interaction,
            s,
        );
        let language = extra(toggle + 6);
        self.button(
            p,
            extra(toggle + 10),
            Target::Menu(Menu::Offers),
            "Trade offers",
            interaction,
            s,
        );
        self.button(
            p,
            extra(toggle + 7),
            Target::Note(crate::presentation::notes::Action::Open),
            "Notes and images",
            interaction,
            s,
        );
        self.button(
            p,
            extra(toggle + 8),
            Target::Preset(crate::presentation::presets::Action::Open(
                crate::domain::presets::Kind::Stash,
            )),
            "Stash searches and commands",
            interaction,
            s,
        );
        self.button(
            p,
            cell(extra(toggle + 9), 0., 0.62),
            Target::Keymap(super::keymap::Action::Open),
            "Keyboard shortcuts",
            interaction,
            s,
        );
        self.button(
            p,
            cell(extra(toggle + 9), 0.62, 1.),
            Target::ToggleTips,
            if interaction.show_tips {
                "Tips: on"
            } else {
                "Tips: off"
            },
            interaction,
            s,
        );
        self.label(
            p,
            cell(language, 0., 0.4),
            "Trade website",
            12. * s,
            INK,
            true,
        );
        self.choice_button(
            p,
            cell(language, 0.4, 1.),
            Menu::TradeLanguage,
            model,
            interaction,
            s,
        );
    }
}
