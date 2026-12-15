use super::*;
use crate::presentation::progress::Line;
use retinue_client::reload::Gate;

#[derive(Default, Debug, Clone, Copy, PartialEq, Eq)]
pub(in crate::presentation) struct Hud {
    pub line: Option<Line>,
    pub gear: bool,
}

impl Hud {
    pub fn visible(self) -> bool {
        self.gear || self.line.is_some()
    }
}

impl Interaction {
    pub fn from_settings(preferences: &crate::domain::preferences::Preferences) -> Self {
        Self {
            show_xp: preferences.show_xp,
            corner_button: preferences.corner_button,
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
            corner_button: self.corner_button,
            ..Self::default()
        };
        true
    }

    pub(in crate::presentation) fn update_hud(&mut self, line: Option<Line>, gear: bool) -> bool {
        let next = Hud { line, gear };
        std::mem::replace(&mut self.hud, next) != next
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
        let (min_width, min_height) = if input.market.is_some() {
            (480., 440.)
        } else {
            (372., 312.)
        };
        let s = frame
            .scale
            .min(size.0 as f32 / min_width)
            .min(size.1 as f32 / min_height);
        self.start_artwork(s);
        let mut p = Recording::new(size);
        if let Some(market) = input.market.as_deref() {
            self.paint_market(&mut p, input, market, model, size, s);
        } else if input.settings.is_some() {
            self.paint_settings_window(&mut p, input, size, s, frame.zoom);
        } else {
            if let Some(line) = input.hud.line {
                self.bounds = line.draw(&mut p, size, s, &self.ui_semibold);
            }
            if input.hud.gear {
                let side = px(28, s);
                let rect = Rect {
                    x: size.0.saturating_sub(side + px(8, s)),
                    y: px(8, s),
                    width: side,
                    height: side,
                };
                p.section(Key::new("poe.launcher", 0), rect);
                let active = input.hover == Some(Target::OpenSettings);
                p.fill(
                    rect,
                    px(3, s),
                    rgba(22, 21, 18, if active { 240 } else { 128 }),
                );
                self.icon_button(&mut p, rect, Target::OpenSettings, Icon::Settings, input, s);
                self.bounds = if input.hud.line.is_some() {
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
        size: (u32, u32),
        s: f32,
        zoom: f32,
    ) {
        let session = input.menu == Some(Menu::Session);
        let width = px(if session { 348 } else { 280 }, s);
        let title = px(28, s);
        let height = title + px(if session { 248 } else { 158 }, s);
        let (x, y) = input
            .position
            .unwrap_or((size.0.saturating_sub(width + px(8, s)), px(8, s)));
        let panel = Rect {
            x: x.min(size.0.saturating_sub(width)),
            y: y.min(size.1.saturating_sub(height)),
            width,
            height,
        };
        let body = self.window(p, input, panel, "Retinue - Settings", "poe.settings", s);
        if session {
            self.paint_recap(p, body, input, s);
        } else {
            let row = Rect {
                x: body.x + px(6, s),
                y: body.y + px(4, s),
                width: width - px(12, s),
                height: px(30, s),
            };
            self.paint_general_settings(p, row, 1, input, s, zoom);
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
    }
}
