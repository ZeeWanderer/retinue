use super::*;
use crate::data::evaluation::Modifier;
use crate::domain::preferences::{Warning, Warnings};
use std::collections::BTreeSet;

const ALERT: [u8; 4] = rgba(255, 151, 126, 255);

#[cfg(test)]
mod tests;

#[derive(Clone, Copy, Debug, Hash, PartialEq, Eq)]
pub enum WarningAction {
    Off,
    Any,
    Minimum,
    Maximum,
    Decrease,
    Increase,
}

fn modifier(model: &EvaluateModel, index: usize) -> Option<(&str, &Modifier)> {
    let item = &model.inspection.as_ref()?.item;
    if item.waystone_catalog.as_deref()? != "ready" || item.unidentified {
        return None;
    }
    let row = item.modifiers.get(index)?;
    Some((row.warning_id.as_deref()?, row))
}

impl Interaction {
    pub(super) fn warning_limit(&self, model: &EvaluateModel, index: usize) -> Option<f64> {
        let (id, row) = modifier(model, index)?;
        let roll = row.warning_roll?;
        Some(
            self.warning_limit
                .unwrap_or_else(|| match model.waystone_warnings.get(id) {
                    Some(Warning::Minimum(v) | Warning::Maximum(v)) => *v,
                    _ => roll,
                }),
        )
    }

    pub(crate) fn change_warning(
        &mut self,
        model: &mut EvaluateModel,
        action: WarningAction,
    ) -> bool {
        let Some(Menu::Warning(index)) = self.menu else {
            return false;
        };
        let Some((id, _)) = modifier(model, index) else {
            return false;
        };
        let limit = self.warning_limit(model, index);
        let rule = match action {
            WarningAction::Off => None,
            WarningAction::Any => Some(Warning::Any),
            WarningAction::Minimum | WarningAction::Maximum => {
                let Some(value) = limit else { return false };
                Some(if action == WarningAction::Minimum {
                    Warning::Minimum(value)
                } else {
                    Warning::Maximum(value)
                })
            }
            WarningAction::Decrease | WarningAction::Increase => {
                let step = if action == WarningAction::Increase {
                    1.
                } else {
                    -1.
                };
                self.warning_limit = limit.map(|v| (v + step).clamp(-1e9, 1e9));
                return false;
            }
        };
        self.close_popup();
        let id = id.to_owned();
        match rule {
            Some(rule) => model.waystone_warnings.insert(id, rule) != Some(rule),
            None => model.waystone_warnings.remove(&id).is_some(),
        }
    }
}

fn summary(item: &Item, rules: &Warnings) -> (String, [u8; 4]) {
    if item.unidentified {
        return ("Unidentified: modifiers hidden".into(), ACCENT);
    }
    let problem = match item.waystone_catalog.as_deref() {
        Some("ready") => None,
        Some("loading") => return ("Checking modifiers...".into(), MUTED),
        Some("stale") => Some("Outdated modifier data"),
        Some("unknown_base") => Some("Unknown Waystone base"),
        _ => Some("Modifier data unavailable"),
    };
    if let Some(reason) = problem {
        return (format!("Not checked: {reason}"), ACCENT);
    }
    let mut matches = BTreeSet::new();
    let mut partial = false;
    for row in &item.modifiers {
        let Some(id) = &row.warning_id else {
            partial = true;
            continue;
        };
        if let Some(rule) = rules.get(id) {
            match rule.matches(row.warning_roll) {
                Some(true) => {
                    matches.insert(id);
                }
                None => partial = true,
                Some(false) => {}
            }
        }
    }
    if item.modifiers.is_empty() && item.rarity != "Normal" {
        return ("Not checked: missing modifiers".into(), ACCENT);
    }
    let mut message = match matches.len() {
        0 if rules.is_empty() => "No warnings configured".into(),
        0 if partial => "No match among checked modifiers".into(),
        0 => "No matching warnings".into(),
        1 => "1 warning".into(),
        n => format!("{n} warnings"),
    };
    if partial {
        message.push_str("  /  Incomplete check");
    }
    let color = if !matches.is_empty() {
        ALERT
    } else if partial {
        ACCENT
    } else {
        MUTED
    };
    (message, color)
}

impl PanelArtwork {
    pub(super) fn paint_waystone_summary(
        &self,
        p: &mut Canvas,
        rect: Rect,
        model: &EvaluateModel,
        s: f32,
    ) {
        let (text, color) = summary(model.item().unwrap(), &model.waystone_warnings);
        self.label(p, rect, &text, 13.0 * s, color, false);
    }

    pub(super) fn paint_waystone_modifier(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        row: &Row,
        index: usize,
        model: &EvaluateModel,
        input: &Interaction,
        s: f32,
    ) {
        let text = cell(rect, 0., 0.78);
        let control = cell(rect, 0.78, 0.99);
        let Some((id, m)) = modifier(model, index) else {
            self.paint_item_row(p, text, row, "", false, s);
            self.label(p, control, "Unchecked", 11. * s, MUTED, false);
            return;
        };
        let rule = model.waystone_warnings.get(id);
        let hit = rule.and_then(|r| r.matches(m.warning_roll)) == Some(true);
        if hit {
            fill(p, rect, rgba(75, 32, 24, 255));
        }
        self.paint_row_text(p, text, row, "", false, if hit { ALERT } else { BLUE }, s);
        let label = match rule {
            None => "Warn...".into(),
            Some(Warning::Any) => "Any roll".into(),
            Some(Warning::Minimum(v)) => format!("Min {}", number(*v)),
            Some(Warning::Maximum(v)) => format!("Max {}", number(*v)),
        };
        let target = Target::Menu(Menu::Warning(index));
        let height = px(22, s).min(rect.height);
        self.button(
            p,
            Rect {
                y: control.y + (rect.height - height) / 2,
                height,
                ..control
            },
            target,
            &label,
            input,
            s,
        );
    }

    pub(super) fn paint_warning_menu(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        model: &EvaluateModel,
        input: &Interaction,
        index: usize,
        s: f32,
    ) {
        use WarningAction::*;
        let mut row = Rect {
            x: rect.x + px(4, s),
            y: rect.y + px(4, s),
            width: rect.width - px(8, s),
            height: px(30, s),
        };
        self.button(p, cell(row, 0., 0.5), Target::Warning(Off), "Off", input, s);
        self.button(
            p,
            cell(row, 0.5, 1.),
            Target::Warning(Any),
            "Any roll",
            input,
            s,
        );
        if let Some(value) = input.warning_limit(model, index) {
            row.y += row.height;
            self.icon_button(
                p,
                cell(row, 0., 0.2),
                Target::Warning(Decrease),
                Icon::Minus,
                input,
                s,
            );
            self.label(
                p,
                cell(row, 0.2, 0.8),
                &number(value),
                14. * s,
                ACCENT,
                false,
            );
            self.icon_button(
                p,
                cell(row, 0.8, 1.),
                Target::Warning(Increase),
                Icon::Plus,
                input,
                s,
            );
            row.y += row.height;
            self.button(
                p,
                cell(row, 0., 0.5),
                Target::Warning(Minimum),
                "At least",
                input,
                s,
            );
            self.button(
                p,
                cell(row, 0.5, 1.),
                Target::Warning(Maximum),
                "At most",
                input,
                s,
            );
        }
    }
}
