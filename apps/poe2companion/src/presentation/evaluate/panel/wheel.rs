use super::*;
use crate::presentation::radial::Wheel;

impl PanelArtwork {
    pub(super) fn paint_wheel<A: Copy>(
        &mut self,
        p: &mut Recording,
        wheel: &Wheel<A>,
        size: (u32, u32),
        s: f32,
    ) {
        let radius = px(105, s);
        let width = 2 * radius + px(14, s);
        let height = width + px(30, s);
        let x = ((wheel.origin.0 * size.0 as f32) as u32)
            .saturating_sub(width / 2)
            .min(size.0.saturating_sub(width));
        let y = ((wheel.origin.1 * size.1 as f32) as u32)
            .saturating_sub(width / 2)
            .min(size.1.saturating_sub(height));
        self.bounds = Rect {
            x,
            y,
            width,
            height,
        };
        self.panel = self.bounds;
        p.section(Key::new("poe.wheel", 0), self.bounds);
        let (cx, cy) = (x + width / 2, y + width / 2);
        let disc = |p: &mut Canvas, x: u32, y: u32, r: u32, color| {
            p.fill_rounded_rect(x - r, y - r, r * 2, r * 2, r, color)
        };
        disc(p, cx, cy, radius, rgba(17, 17, 14, 237));
        p.draw_ring(cx, cy, radius, u(s), BORDER);
        let sectors = wheel.sectors();
        for index in 0..sectors {
            let at = |angle: f32, r: f32| {
                (
                    (cx as f32 + angle.cos() * radius as f32 * r).round() as u32,
                    (cy as f32 + angle.sin() * radius as f32 * r).round() as u32,
                )
            };
            let edge = wheel.angle(index) - std::f32::consts::PI / sectors as f32;
            let (a, b) = at(edge, 0.21);
            let (c, d) = at(edge, 1.);
            p.draw_line((a as f64, b as f64), (c as f64, d as f64), s as f64, BORDER);
            if let Some(slot) = wheel.slots.get(index) {
                let (mx, my) = at(wheel.angle(index), 0.65);
                let r = px(if sectors > 9 { 16 } else { 21 }, s);
                let active = wheel.selected == Some(index);
                if active {
                    disc(p, mx, my, r, ACCENT);
                }
                let mark = Rect {
                    x: mx - r,
                    y: my - r,
                    width: r * 2,
                    height: r * 2,
                };
                let font_size = if sectors > 9 { 12. * s } else { 15. * s };
                let width = text_width(&self.ui_bold, &slot.mark, font_size).ceil() as u32;
                let x = mark.x + mark.width.saturating_sub(width) / 2;
                p.clip(mark, |p| {
                    p.draw_text_vertically_centered(
                        &self.ui_bold,
                        TextLine::new(x, mark.y, mark.height),
                        font_size,
                        &slot.mark,
                        if active { PANEL } else { INK },
                    )
                });
            }
        }
        p.draw_ring(cx, cy, px(22, s), u(s), BORDER);
        let caption = Rect {
            x,
            y: y + width,
            width,
            height: height - width,
        };
        fill(p, caption, PANEL);
        let title = wheel
            .selected
            .and_then(|i| wheel.slots.get(i))
            .map_or("Cancel", |slot| slot.title.as_str());
        self.label(p, caption, title, 13. * s, ACCENT, false);
    }
}
