use super::*;
use crate::domain::preferences::{
    Warning, Warnings,
    waystones::{GROUPS, SUGGESTED},
};

pub(super) const WIDTH: u32 = 440;
pub(super) const ROWS: usize = 13;
const PAGE: usize = 9;

#[derive(Clone, Copy, Debug, Hash, PartialEq, Eq)]
pub enum Action {
    Page(usize),
    Toggle(usize),
    Suggest,
    Clear,
    Save,
}

struct RuleRow {
    id: String,
    label: String,
    rule: Warning,
    enabled: bool,
}

pub(crate) struct Editor {
    rows: Vec<RuleRow>,
    page: usize,
    pub(crate) error: Option<String>,
}

impl Editor {
    pub(crate) fn new(saved: &Warnings) -> Self {
        let mut rows = Vec::new();
        for (_, group) in GROUPS {
            for &(id, label) in *group {
                rows.push(RuleRow {
                    id: id.into(),
                    label: label.into(),
                    rule: saved.get(id).copied().unwrap_or(Warning::Any),
                    enabled: saved.contains_key(id),
                });
            }
        }
        // A new catalog family can already have a rule set directly from an item.
        for (id, &rule) in saved {
            if !rows.iter().any(|row| row.id == *id) {
                rows.push(RuleRow {
                    id: id.clone(),
                    label: id.clone(),
                    rule,
                    enabled: true,
                });
            }
        }
        Self {
            rows,
            page: 0,
            error: None,
        }
    }

    fn range(&self) -> std::ops::Range<usize> {
        let start: usize = GROUPS
            .iter()
            .take(self.page)
            .map(|(_, group)| group.len())
            .sum();
        if let Some((_, group)) = GROUPS.get(self.page) {
            start..start + group.len()
        } else {
            let start = start + PAGE * (self.page - GROUPS.len());
            start..(start + PAGE).min(self.rows.len())
        }
    }

    fn page_count(&self) -> usize {
        let named: usize = GROUPS.iter().map(|(_, group)| group.len()).sum();
        GROUPS.len() + (self.rows.len() - named).div_ceil(PAGE)
    }

    pub(crate) fn rules(&self) -> Warnings {
        self.rows
            .iter()
            .filter(|r| r.enabled)
            .map(|r| (r.id.clone(), r.rule))
            .collect()
    }

    pub(crate) fn act(&mut self, action: Action) {
        self.error = None;
        match action {
            Action::Page(page) if page < self.page_count() => self.page = page,
            Action::Toggle(index) if self.range().contains(&index) => {
                let row = &mut self.rows[index];
                row.enabled = !row.enabled;
            }
            Action::Suggest => {
                for row in &mut self.rows {
                    row.enabled |= SUGGESTED.iter().any(|&(id, _)| id == row.id);
                }
            }
            Action::Clear => self.rows.iter_mut().for_each(|row| row.enabled = false),
            _ => {}
        }
    }
}

impl PanelArtwork {
    pub(super) fn paint_warning_settings(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        i: &Interaction,
        s: f32,
    ) {
        let Some(editor) = i.warning_settings.as_deref() else {
            return;
        };
        let row = |n| Rect {
            x: rect.x + px(6, s),
            y: rect.y + px(4 + n * 30, s),
            width: rect.width.saturating_sub(px(12, s)),
            height: px(30, s),
        };
        let count = editor.rows.iter().filter(|r| r.enabled).count();
        let title = format!("Waystone warnings ({count})");
        self.item_label(p, row(0), &title, 16. * s, ACCENT);
        let page = editor.page;
        let pages = editor.page_count();
        let section = GROUPS
            .get(page)
            .map_or("Other saved rules", |(name, _)| *name);
        self.label(
            p,
            cell(row(1), 0.22, 0.78),
            &format!("{section}    {} / {pages}", page + 1),
            13. * s,
            INK,
            false,
        );
        if page > 0 {
            self.button(
                p,
                cell(row(1), 0., 0.22),
                Target::WarningSettings(Action::Page(page - 1)),
                "Previous",
                i,
                s,
            );
        }
        if page + 1 < pages {
            self.button(
                p,
                cell(row(1), 0.78, 1.),
                Target::WarningSettings(Action::Page(page + 1)),
                "Next",
                i,
                s,
            );
        }
        for (n, index) in editor.range().enumerate() {
            let entry = &editor.rows[index];
            let area = row(n as u32 + 2);
            let target = Target::WarningSettings(Action::Toggle(index));
            self.hits.push(Hit { target, rect: area });
            if i.hover == Some(target) {
                fill(p, area, rgba(59, 55, 43, 255));
            } else if n % 2 == 0 {
                fill(p, area, rgba(28, 27, 23, 255));
            }
            self.label(p, cell(area, 0., 0.7), &entry.label, 13. * s, INK, true);
            let rule = match (entry.enabled, entry.rule) {
                (false, _) => "Off".into(),
                (true, Warning::Any) => "Any roll".into(),
                (true, Warning::Minimum(v)) => format!("At least {}", number(v)),
                (true, Warning::Maximum(v)) => format!("At most {}", number(v)),
            };
            self.label(
                p,
                cell(area, 0.7, 1.),
                &rule,
                13. * s,
                if entry.enabled { ACCENT } else { MUTED },
                false,
            );
        }
        if let Some(message) = &editor.error {
            self.label(
                p,
                row(11),
                message,
                12. * s,
                rgba(249, 149, 114, 255),
                false,
            );
        }
        for (from, to, action, title) in [
            (
                0.,
                0.34,
                Target::WarningSettings(Action::Suggest),
                "Add suggested",
            ),
            (
                0.34,
                0.56,
                Target::WarningSettings(Action::Clear),
                "Clear all",
            ),
            (0.56, 0.78, Target::Menu(Menu::Settings), "Cancel"),
            (0.78, 1., Target::WarningSettings(Action::Save), "Save"),
        ] {
            self.button(p, cell(row(12), from, to), action, title, i, s);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::domain::preferences::Preferences;

    #[test]
    fn suggestions_do_not_reset_an_empty_selection_or_replace_custom_limits() {
        let fresh: Preferences = serde_json::from_str("{}").unwrap();
        assert_eq!(fresh.waystone_warnings.len(), 7);
        assert_eq!(
            fresh.waystone_warnings["MapMonsterCritIncrease"],
            Warning::Any
        );
        let empty: Preferences = serde_json::from_str(r#"{"waystone_warnings":{}}"#).unwrap();
        assert!(empty.waystone_warnings.is_empty());
        let mut saved = Warnings::new();
        saved.insert("MapPlayerMaximumResists".into(), Warning::Minimum(12.));
        saved.insert("MapMonsterDamageIncrease".into(), Warning::Maximum(15.));
        let mut draft = Editor::new(&saved);
        draft.act(Action::Suggest);
        let rules = draft.rules();
        assert_eq!(rules.len(), 8);
        assert!(saved.iter().all(|(k, v)| rules.get(k) == Some(v)));
        draft.act(Action::Clear);
        assert!(draft.rules().is_empty());
        draft.act(Action::Toggle(0));
        assert_eq!(
            draft.rules()["MapPlayerMaximumResists"],
            Warning::Minimum(12.)
        );
        assert_eq!(saved.len(), 2);
    }

    #[test]
    fn pages_cover_every_family_once_including_saved_rules_from_newer_catalogs() {
        let saved: Warnings = (0..PAGE + 1)
            .map(|i| (format!("New{i}"), Warning::Any))
            .collect();
        let mut editor = Editor::new(&saved);
        assert_eq!(editor.rules(), saved);
        assert_eq!(editor.page_count(), GROUPS.len() + 2);
        let mut seen = std::collections::BTreeSet::new();
        for page in 0..editor.page_count() {
            editor.act(Action::Page(page));
            assert!((1..=PAGE).contains(&editor.range().len()));
            for index in editor.range() {
                assert!(seen.insert(editor.rows[index].id.clone()));
                editor.act(Action::Toggle(index));
            }
        }
        assert_eq!(seen.len(), editor.rows.len());
        assert!(saved.keys().all(|id| !editor.rules().contains_key(id)));
        assert_eq!(editor.rules().len(), 32);
    }
}
