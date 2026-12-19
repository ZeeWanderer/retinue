use super::*;
use crate::domain::preferences::profiles::{CUSTOM_LIMIT, Category, Profiles, Rule, SECTIONS};

#[derive(Clone, Copy, Debug, Eq, PartialEq, Hash)]
pub enum Action {
    Open,
    Select(usize),
    Add,
    Move(i8),
    Remove,
    Category(usize),
    Default(usize),
    Bound { upper: bool, delta: i8 },
    Copy,
    Section(usize),
    Hidden,
    Save,
}

pub struct Editor {
    pub draft: Profiles,
    pub position: Option<(u32, u32)>,
    pub error: Option<String>,
    index: usize,
}

impl Editor {
    pub fn new(draft: Profiles) -> Self {
        Self {
            draft,
            position: None,
            error: None,
            index: 0,
        }
    }

    pub fn current(&self) -> &Rule {
        &self.draft.rules[self.index]
    }

    pub fn name(&mut self) -> Option<&mut String> {
        let rule = &mut self.draft.rules[self.index];
        rule.custom().then_some(&mut rule.name)
    }

    pub fn act(&mut self, action: Action) {
        self.error = None;
        let rules = &mut self.draft.rules;
        let count = rules.len();
        let rule = &mut rules[self.index];
        match action {
            Action::Select(i) if i < count => self.index = i,
            Action::Add => {
                if let Some(i) = self.draft.add() {
                    self.index = i;
                }
            }
            Action::Move(delta) => {
                let next = self
                    .index
                    .saturating_add_signed(delta as isize)
                    .min(rules.len() - 1);
                rules.swap(self.index, next);
                self.index = next;
            }
            Action::Remove if rule.custom() => {
                self.draft.remove(self.index);
                self.index = self.index.min(self.draft.rules.len() - 1);
            }
            Action::Category(i) => {
                let category = Category::ALL[i];
                if rule.categories.contains(&category) {
                    rule.categories.retain(|&c| c != category);
                } else {
                    rule.categories.push(category);
                }
                self.draft.repair_defaults();
            }
            Action::Default(i) => {
                if !rule.categories.contains(&Category::ALL[i]) {
                    rule.categories.push(Category::ALL[i]);
                }
                self.draft.defaults[i] = rule.id;
            }
            Action::Bound { upper: true, delta } if rule.custom() => {
                rule.upper = (rule.upper + delta).clamp(rule.lower.max(-49), 50);
            }
            Action::Bound {
                upper: false,
                delta,
            } if rule.custom() => {
                rule.lower = (rule.lower + delta).clamp(-50, rule.upper.min(49));
            }
            Action::Copy if rule.custom() => rule.copy = !rule.copy,
            Action::Section(i) if rule.custom() && !rule.copy => {
                let section = SECTIONS[i];
                if rule.sections.iter().any(|s| s == section) {
                    rule.sections.retain(|s| s != section);
                } else {
                    rule.sections.push(section.to_owned());
                }
            }
            Action::Hidden => self.draft.show_hidden = !self.draft.show_hidden,
            _ => {}
        }
    }
}

impl PanelArtwork {
    pub(super) fn paint_profiles(
        &mut self,
        p: &mut Recording,
        input: &Interaction,
        editor: &Editor,
        size: (u32, u32),
        s: f32,
    ) {
        use Action::{Add, Bound, Copy, Default, Hidden, Move, Remove, Save, Section, Select};
        let width = px(532, s);
        let height = px(516, s);
        let max = (size.0.saturating_sub(width), size.1.saturating_sub(height));
        let (x, y) = editor.position.unwrap_or((max.0 / 2, max.1 / 2));
        let panel = Rect {
            x: x.min(max.0),
            y: y.min(max.1),
            width,
            height,
        };
        let body = self.window(p, input, panel, "Evaluate profiles", "poe.profiles", s);
        let area = |left, top, w, h| Rect {
            x: body.x + px(left, s),
            y: body.y + px(top, s),
            width: px(w, s),
            height: px(h, s),
        };
        let target = Target::ProfileEditor;
        let draft = &editor.draft;
        let rule = editor.current();
        let header =
            |this: &Self, p: &mut Canvas, r, title| this.label(p, r, title, 12.0 * s, ACCENT, true);
        header(self, p, area(8, 7, 174, 24), "Profiles");
        fill(p, area(187, 10, 1, 421), BORDER);
        for (i, r) in draft.rules.iter().enumerate() {
            let rect = area(8, 34 + i as u32 * 27, 172, 27);
            self.profile_choice(p, rect, Select(i), r.label(), i == editor.index, input, s);
        }
        if draft.rules.len() < CUSTOM_LIMIT + 4 {
            self.button(
                p,
                area(8, 34 + draft.rules.len() as u32 * 27, 172, 28),
                target(Add),
                "Add profile",
                input,
                s,
            );
        }
        self.button(
            p,
            area(8, 364, 85, 30),
            target(Move(-1)),
            "Move up",
            input,
            s,
        );
        self.button(
            p,
            area(93, 364, 87, 30),
            target(Move(1)),
            "Move down",
            input,
            s,
        );
        if rule.custom() {
            self.button(
                p,
                area(8, 396, 172, 30),
                target(Remove),
                "Remove profile",
                input,
                s,
            );
            self.text_field(
                p,
                area(200, 9, 320, 27),
                Target::ProfileName,
                &rule.name,
                "Profile name",
                true,
                input,
                s,
            );
        } else {
            header(self, p, area(196, 9, 324, 27), rule.label());
        }
        header(self, p, area(196, 42, 190, 24), "Item categories");
        header(self, p, area(392, 42, 120, 24), "Default");
        for (i, c) in Category::ALL.into_iter().enumerate() {
            let y = 68 + i as u32 * 27;
            self.profile_choice(
                p,
                area(196, y, 186, 26),
                Action::Category(i),
                c.name(),
                rule.categories.contains(&c),
                input,
                s,
            );
            let active = draft.defaults[i] == rule.id;
            self.profile_choice(
                p,
                area(392, y, 130, 26),
                Default(i),
                if active { "Default" } else { "Set default" },
                active,
                input,
                s,
            );
        }
        fill(p, area(200, 207, 318, 1), BORDER);
        for (upper, start, value) in [(false, 196, rule.lower), (true, 360, rule.upper)] {
            let title = if upper { "Maximum" } else { "Minimum" };
            header(self, p, area(start, 211, 154, 22), title);
            if rule.custom() {
                self.hits.push(Hit {
                    target: target(Bound { upper, delta: 0 }),
                    rect: area(start + 29, 234, 95, 26),
                });
                for (offset, delta, icon) in [(0, -1, Icon::Minus), (125, 1, Icon::Plus)] {
                    self.icon_button(
                        p,
                        area(start + offset, 234, 28, 26),
                        target(Bound { upper, delta }),
                        icon,
                        input,
                        s,
                    );
                }
            }
            let label = if value.abs() == 50 {
                "Any".into()
            } else {
                format!("{value:+}%")
            };
            self.label(
                p,
                area(start + 29, 234, 95, 26),
                &label,
                12. * s,
                INK,
                false,
            );
        }
        if rule.custom() {
            self.profile_choice(
                p,
                area(196, 263, 320, 26),
                Copy,
                "Copy selected modifiers",
                rule.copy,
                input,
                s,
            );
        }
        if !rule.copy && (!rule.sections.is_empty() || rule.custom()) {
            const NAMES: [&str; 10] = [
                "Explicit",
                "Implicit",
                "Ranked totals",
                "Fractured",
                "Desecrated",
                "Crafted",
                "Enchantment",
                "Rune",
                "Skill",
                "Sanctum",
            ];
            for (i, &section) in SECTIONS.iter().enumerate() {
                let rect = area(
                    196 + 164 * (i % 2) as u32,
                    291 + (i / 2) as u32 * 27,
                    158,
                    26,
                );
                let active = rule.sections.iter().any(|s| s == section);
                if rule.custom() {
                    self.profile_choice(p, rect, Section(i), NAMES[i], active, input, s);
                } else if active {
                    self.label(p, rect, NAMES[i], 12. * s, INK, true);
                }
            }
        } else {
            let summary = match rule.id {
                Profile::Quick => "Up to four ranked filters",
                Profile::Exact => "Supported properties and modifiers",
                _ => "Keep the current modifier selection",
            };
            self.label(p, area(196, 294, 320, 27), summary, 12. * s, MUTED, true);
        }
        fill(p, area(10, 432, 512, 1), BORDER);
        self.profile_choice(
            p,
            area(8, 445, 179, 28),
            Hidden,
            "Show hidden mods",
            draft.show_hidden,
            input,
            s,
        );
        self.label(
            p,
            area(192, 442, 222, 32),
            editor
                .error
                .as_deref()
                .unwrap_or("Applies on the next item"),
            12. * s,
            if editor.error.is_some() {
                rgba(255, 130, 110, 255)
            } else {
                MUTED
            },
            false,
        );
        self.button(p, area(416, 442, 106, 33), target(Save), "Save", input, s);
    }

    fn profile_choice(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        action: Action,
        label: &str,
        active: bool,
        input: &Interaction,
        s: f32,
    ) {
        let target = Target::ProfileEditor(action);
        self.hits.push(Hit { target, rect });
        if active || input.hover == Some(target) {
            fill(
                p,
                rect,
                if input.hover == Some(target) {
                    rgba(54, 49, 39, 255)
                } else {
                    rgba(38, 34, 26, 255)
                },
            );
        }
        if active {
            fill(
                p,
                Rect {
                    width: px(2, s),
                    ..rect
                },
                ACCENT,
            );
        }
        self.label(
            p,
            rect,
            label,
            12. * s,
            if active { ACCENT } else { MUTED },
            true,
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn profile_edits_preserve_identity_and_valid_defaults() {
        let mut editor = Editor::new(Profiles::default());
        assert!(editor.name().is_none());
        editor.act(Action::Remove);
        assert_eq!(editor.draft.rules.len(), 4);
        editor.act(Action::Add);
        *editor.name().unwrap() = "Armour".into();
        editor.act(Action::Section(0));
        editor.act(Action::Hidden);
        editor.act(Action::Default(1));
        editor.act(Action::Bound {
            upper: true,
            delta: -40,
        });
        editor.act(Action::Bound {
            upper: false,
            delta: -15,
        });
        editor.act(Action::Move(-1));
        let id = editor.current().id;
        assert_eq!(editor.draft.defaults[1], id);
        assert_eq!(editor.draft.validate(), Ok(()));
        assert_eq!(
            editor.draft.recipes(),
            [serde_json::json!({
                "id":1,"lower":-15,"upper":10,"sections":["explicit"]
            })]
        );
        let data = serde_json::json!({"league":"Standard","profiles":editor.draft});
        let prefs: crate::domain::preferences::Preferences = serde_json::from_value(data).unwrap();
        assert_eq!(prefs.profiles, editor.draft);
        editor.act(Action::Category(1));
        assert_ne!(editor.draft.defaults[1], id);
        editor.act(Action::Default(0));
        editor.act(Action::Remove);
        assert_ne!(editor.draft.defaults[0], id);
        editor.act(Action::Add);
        assert_ne!(editor.current().id, id);
        *editor.name().unwrap() = " Quick Price ".into();
        assert!(editor.draft.validate().is_err());
    }

    #[test]
    fn invalid_profiles_leave_other_settings_intact() {
        for profiles in [serde_json::json!({"rules":[]}), serde_json::Value::Null] {
            let prefs: crate::domain::preferences::Preferences = serde_json::from_value(
                serde_json::json!({"league":"Standard","show_xp":true,"profiles":profiles}),
            )
            .unwrap();
            assert_eq!(prefs.league, "Standard");
            assert!(prefs.show_xp);
            assert_eq!(prefs.profiles, Profiles::default());
        }
    }
}
