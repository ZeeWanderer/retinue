use super::super::art;
use super::*;

struct Caption {
    label: Label,
    width: f32,
}
impl Caption {
    fn prepare(c: art::Caption, scope: &FontScope) -> Self {
        FACES.with(|f| {
            let font = if c.medium { &f.medium } else { &f.regular };
            let text = c.resolve(font);
            let style = TextStyle::new(font.clone(), c.size, Color::from_bgra(TEXT));
            let p = Paragraph::new(text.as_ref(), &style, None);
            let width = p.ideal_width().unwrap();
            let l = p.layout(width, TextAlignment::Leading).unwrap();
            Self {
                label: Label::bind(scope, l.shaped().runs(), l.size.height, TEXT),
                width,
            }
        })
    }
}
#[derive(Clone)]
pub(super) struct Chrome(Arc<art::Captions<Caption>>);
impl PartialEq for Chrome {
    fn eq(&self, rhs: &Self) -> bool {
        Arc::ptr_eq(&self.0, &rhs.0)
    }
}
pub(super) fn chrome(s: &f32, scope: &FontScope) -> Chrome {
    Chrome(Arc::new(art::Captions::prepare(*s, |c| {
        Caption::prepare(c, scope)
    })))
}
#[derive(Clone)]
pub(super) struct Dialog(Arc<art::Dialog<Caption>>);
impl PartialEq for Dialog {
    fn eq(&self, rhs: &Self) -> bool {
        Arc::ptr_eq(&self.0, &rhs.0)
    }
}
pub(super) fn dialog(
    target: &Option<Action>,
    width: &u32,
    s: &f32,
    scope: &FontScope,
) -> Option<Dialog> {
    Some(Dialog(Arc::new(art::Dialog::prepare(
        (*target)?,
        *width,
        *s,
        |c| Caption::prepare(c, scope),
    ))))
}
fn label(p: &mut Painter<'_>, label: &Label, x: f32, y: f32, ink: Ink) -> Result<(), PainterError> {
    for run in label.runs.as_ref().map_err(|e| *e)?.iter() {
        run.draw(p, (f64::from(x), f64::from(y)), Color::from_bgra(ink));
    }
    Ok(())
}
impl art::Brush<Caption> for Painter<'_> {
    type Error = PainterError;
    fn fill(&mut self, r: Rect, radius: u32, ink: Ink) {
        self.fill_rounded_rect(r.x, r.y, r.width, r.height, radius, ink);
    }
    fn outline(&mut self, r: Rect, radius: u32, stroke: u32, ink: Ink) {
        self.outline(r, radius, stroke, ink);
    }
    fn caption(
        &mut self,
        c: &Caption,
        position: art::Placement,
        ink: Ink,
    ) -> Result<(), Self::Error> {
        match position {
            art::Placement::Top(x, y) => label(self, &c.label, x as f32, y as f32, ink),
            art::Placement::Center(r) => {
                let x = ((r.width as f32 - c.width) * 0.5).max(0.);
                let y = (r.height as f32 - c.label.height) * 0.5;
                self.viewport(r, (r.x as i32, r.y as i32), |p| {
                    label(p, &c.label, x, y, ink)
                })
            }
        }
    }
}
impl Epoch {
    pub(super) fn chrome_layout(&self) -> art::ChromeLayout {
        let viewport = self.placement.viewport();
        art::ChromeLayout {
            size: self.window.size,
            scale: self.scale,
            left: self.window.left,
            viewport: viewport.clip,
            offset: (i64::from(viewport.clip.y) - i64::from(viewport.origin.1)).max(0) as f32,
            maximum: self.content.0.height.saturating_sub(viewport.clip.height) as f32,
        }
    }
    pub(super) fn paint(&self, p: &mut Painter<'_>) -> Result<(), PainterError> {
        for layer in self.placement.0 {
            p.viewport(layer.clip, layer.origin, |p| match layer.source {
                super::super::CONTENT => {
                    for e in &self.content.0.elements {
                        match e {
                            Element::Panel(r, kind) => kind.paint(p, r.rect(), self.scale),
                            Element::Button(index) => {
                                let b = &self.content.0.controls[*index];
                                art::button(
                                    p,
                                    &self.chrome.0,
                                    self.scale,
                                    self.interaction,
                                    b.action,
                                    b.bounds.rect(),
                                    b.enabled,
                                )?;
                            }
                            Element::Label(r, l, _) => label(p, l, r.x, r.y, l.ink)?,
                        }
                    }
                    Ok(())
                }
                super::super::CHROME => self.chrome_layout().paint(
                    p,
                    &self.chrome.0,
                    self.dialog.as_ref().map(|d| d.0.as_ref()),
                    self.interaction,
                ),
                _ => unreachable!("unknown surface layer"),
            })?;
        }
        Ok(())
    }
}
