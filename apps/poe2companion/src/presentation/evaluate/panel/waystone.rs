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
    verified(item, index)
}

fn verified(item: &Item, index: usize) -> Option<(&str, &Modifier)> {
    if item.waystone_catalog.as_deref()? != "ready" || item.unidentified {
        return None;
    }
    let row = item.modifiers.get(index)?;
    Some((row.warning_id.as_deref()?, row))
}

// Move only roll annotations like 32(35-30) to the rule menu. Keep ordinary
// parentheses, including those that describe the effect, on the item.
fn roll_annotations(text: &str) -> impl Iterator<Item = (usize, &str)> {
    text.match_indices('(').filter_map(|(start, _)| {
        let (range, _) = text[start + 1..].split_once(')')?;
        (text[..start].ends_with(|c: char| c.is_ascii_digit())
            && range.bytes().any(|b| b.is_ascii_digit())
            && range
                .bytes()
                .all(|b| b.is_ascii_digit() || matches!(b, b'.' | b'+' | b'-')))
        .then_some((start, range))
    })
}

fn concise_roll(text: &str) -> String {
    let mut result = String::with_capacity(text.len());
    let mut from = 0;
    for (start, range) in roll_annotations(text) {
        result.push_str(&text[from..start]);
        from = start + range.len() + 2;
    }
    result.push_str(&text[from..]);
    result
}

fn same_warning(a: &Modifier, b: &Modifier) -> bool {
    a.warning_id.is_some()
        && a.warning_id == b.warning_id
        && a.warning_roll.is_none()
        && b.warning_roll.is_none()
        && a.section == b.section
}

fn warning_details(model: &EvaluateModel, index: usize) -> String {
    let Some((id, m)) = modifier(model, index) else {
        return String::new();
    };
    let mut details = Vec::new();
    if let Some(tier) = &m.tier_info {
        details.push(format!("Tier {}", tier.current));
    }
    if let Some(item) = model.item() {
        let ranges: Vec<_> = std::iter::once(m)
            .chain(
                item.modifiers[index + 1..]
                    .iter()
                    .take_while(|other| same_warning(m, other)),
            )
            .flat_map(|row| roll_annotations(&row.text).map(|(_, range)| range))
            .collect();
        if !ranges.is_empty() {
            details.push(format!("Range: {}", ranges.join(", ")));
        }
    }
    details.push(match model.waystone_warnings.get(id) {
        None => "Warning: Off".into(),
        Some(Warning::Any) => "Warning: Any roll".into(),
        Some(Warning::Minimum(v)) => format!("Warning: At least {}", number(*v)),
        Some(Warning::Maximum(v)) => format!("Warning: At most {}", number(*v)),
    });
    details.join("    /    ")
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
    pub(super) fn append_waystone_row(
        &self,
        rows: &mut Vec<Row>,
        item: &Item,
        index: usize,
        s: f32,
    ) {
        let m = &item.modifiers[index];
        let checked = verified(item, index).is_some();
        let pending = item.waystone_catalog.as_deref() == Some("loading");
        let width = if checked || pending {
            CONTENT
        } else {
            CONTENT * 0.78
        };
        let text = if checked || pending {
            concise_roll(&m.text)
        } else {
            m.text.clone()
        };
        let lines = wrap(
            &self.item,
            &text,
            ITEM_TEXT_SIZE * s,
            ((width - 32.) * s) as u32,
        );
        if checked
            && let Some(last) = rows.last_mut()
            && let Some(previous) = last.modifier
            && same_warning(&item.modifiers[previous], m)
        {
            last.lines.extend(lines);
            return;
        }
        rows.push(Row {
            lines,
            modifier: Some(index),
            separator: false,
            query: None,
        });
    }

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
        let Some((id, m)) = modifier(model, index) else {
            if model
                .item()
                .and_then(|item| item.waystone_catalog.as_deref())
                == Some("loading")
            {
                self.paint_item_row(p, rect, row, "", false, s);
                return;
            }
            self.paint_item_row(p, cell(rect, 0., 0.78), row, "", false, s);
            self.label(
                p,
                cell(rect, 0.78, 0.99),
                "Unchecked",
                11. * s,
                MUTED,
                false,
            );
            return;
        };
        let rule = model.waystone_warnings.get(id);
        let hit = rule.and_then(|r| r.matches(m.warning_roll)) == Some(true);
        let target = Target::Menu(Menu::Warning(index));
        self.hits.push(Hit { target, rect });
        if input.hover == Some(target) || input.menu == Some(Menu::Warning(index)) {
            fill(p, rect, rgba(37, 36, 30, 255));
        }
        self.paint_row_text(p, rect, row, "", false, if hit { ALERT } else { BLUE }, s);
        Self::menu_chevron(p, rect, s);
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
        self.label(
            p,
            row,
            &warning_details(model, index),
            12. * s,
            ACCENT,
            false,
        );
        row.y += row.height;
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
