use super::*;
use crate::data::evaluation::{Modifier, PropertySpan};
use std::ops::Range;

#[derive(Default)]
pub(super) struct ItemStyle {
    runs: Vec<Run>,
    pub tier: Option<(String, [u8; 4])>,
}

struct Run {
    line: usize,
    bytes: Range<usize>,
    color: [u8; 4],
}

fn value_color(kind: u32) -> [u8; 4] {
    match kind {
        1 | 8 => BLUE,
        2 | 27 => rgba(210, 0, 0, 255),
        4 => rgba(150, 0, 0, 255),
        5 => rgba(54, 100, 146, 255),
        6 => rgba(255, 215, 0, 255),
        7 => rgba(208, 32, 144, 255),
        9 => rarity_color("Rare"),
        10 => rarity_color("Unique"),
        18 => rarity_color("Currency"),
        _ => ITEM_VALUE,
    }
}

impl ItemStyle {
    pub fn modifier(m: &Modifier) -> Self {
        let affix = m.decorator.as_ref().and_then(|d| d.affix.as_deref());
        let (prefix, color) = match affix {
            Some("Prefix") => ("P", rgba(236, 118, 118, 255)),
            Some("Suffix") => ("S", rgba(122, 175, 241, 255)),
            _ => ("T", ITEM_LABEL),
        };
        let tier = m
            .tier_info
            .as_ref()
            .map(|t| t.current)
            .or_else(|| m.decorator.as_ref()?.tier)
            .filter(|&n| (1..=999).contains(&n))
            .map(|n| (format!("{prefix}{n}"), color));
        Self {
            tier,
            ..Self::default()
        }
    }

    // Spans refer to the unwrapped UTF-8 string, not to character indices
    // or positions in a line. Split once when preparing the item.
    fn set_spans(&mut self, text: &str, lines: &[&str], spans: &[PropertySpan]) {
        let mut last = 0;
        for span in spans {
            let (start, end) = (span.start, span.end);
            if start < last || start >= end || text.get(start..end).is_none() {
                self.runs.clear();
                return;
            }
            last = end;
        }
        let mut remaining = spans;
        let mut cursor = 0;
        for (line, part) in lines.iter().enumerate() {
            // Wrapped lines omit trailing space. Consume each matched slice once.
            let offset = cursor
                + text[cursor..]
                    .find(part)
                    .expect("wrapped text is a subslice");
            let limit = offset + part.len();
            cursor = limit;
            while let Some(span) = remaining.first() {
                if span.start >= limit {
                    break;
                }
                if span.end > offset {
                    self.runs.push(Run {
                        line,
                        bytes: (span.start.max(offset) - offset)..(span.end.min(limit) - offset),
                        color: value_color(span.kind),
                    });
                }
                if span.end > limit {
                    break;
                }
                remaining = &remaining[1..];
            }
        }
    }

    pub fn has_values(&self) -> bool {
        !self.runs.is_empty()
    }
}

impl PanelArtwork {
    pub(super) fn property_row(
        &self,
        raw: &str,
        spans: &[PropertySpan],
        augmented: bool,
        modifier: Option<usize>,
        s: f32,
    ) -> Row {
        let mut style = ItemStyle::default();
        let text = raw
            .strip_suffix(" (augmented)")
            .filter(|_| spans.is_empty())
            .unwrap_or(raw);
        let lines = wrap_text(&self.item, text, ITEM_TEXT_SIZE * s, (CONTENT - 32.) * s);
        if spans.is_empty() {
            if let Some((label, _)) = text.split_once(": ") {
                let span = PropertySpan {
                    start: label.len() + 2,
                    end: text.len(),
                    kind: u32::from(augmented || raw != text),
                };
                style.set_spans(text, &lines, &[span]);
            }
        } else {
            style.set_spans(text, &lines, spans);
        }
        Row {
            lines: lines.into_iter().map(str::to_owned).collect(),
            style,
            modifier,
            separator: false,
            query: None,
        }
    }

    pub(super) fn paint_value_line(
        &self,
        p: &mut Canvas,
        row: &Row,
        index: usize,
        rect: Rect,
        s: f32,
    ) {
        let text = &row.lines[index];
        let size = ITEM_TEXT_SIZE * s;
        let x = rect.x
            + rect
                .width
                .saturating_sub(text_width(&self.item, text, size).ceil() as u32)
                / 2;
        let mut start = 0;
        let mut draw = |end, color| {
            if start < end {
                let offset = if start == 0 {
                    0
                } else {
                    text_width(&self.item, &text[..start], size).round() as u32
                };
                p.draw_text_vertically_centered(
                    &self.item,
                    TextLine::new(x + offset, rect.y, rect.height),
                    size,
                    &text[start..end],
                    color,
                );
                start = end;
            }
        };
        for span in row.style.runs.iter().filter(|r| r.line == index) {
            draw(span.bytes.start, ITEM_LABEL);
            draw(span.bytes.end, span.color);
        }
        draw(text.len(), ITEM_LABEL);
    }
}

// Only numeric annotations immediately following a roll move to hover details.
pub(super) fn roll_annotations(text: &str) -> impl Iterator<Item = (usize, &str)> {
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

pub(super) fn concise_roll(text: &str) -> String {
    let mut result = String::with_capacity(text.len());
    let mut from = 0;
    for (start, range) in roll_annotations(text) {
        result.push_str(&text[from..start]);
        from = start + range.len() + 2;
    }
    result.push_str(&text[from..]);
    result
}

pub(super) fn roll_hint(row: &Modifier) -> Option<String> {
    let ranges: Vec<_> = roll_annotations(&row.text)
        .map(|(_, range)| range)
        .collect();
    (!ranges.is_empty()).then(|| format!("Range: {}", ranges.join(", ")))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn property_spans_survive_utf8_wrapping_and_invalid_metadata_falls_back() {
        let text = "Énergie: 112 113, 32";
        let first = text.find("112").unwrap();
        let second = text.find("32").unwrap();
        let lines = [&text[..first + 3], &text[first + 4..]];
        let span = |start, end, kind| PropertySpan { start, end, kind };
        let mut style = ItemStyle::default();
        style.set_spans(
            text,
            &lines,
            &[span(first, first + 7, 4), span(second, second + 2, 6)],
        );
        assert_eq!(
            style
                .runs
                .iter()
                .map(|r| (r.line, &lines[r.line][r.bytes.clone()], r.color))
                .collect::<Vec<_>>(),
            vec![
                (0, "112", rgba(150, 0, 0, 255)),
                (1, "113", rgba(150, 0, 0, 255)),
                (1, "32", rgba(255, 215, 0, 255))
            ]
        );
        for invalid in [
            vec![span(0, 1, 1)],
            vec![span(0, 4, 1), span(3, second, 1)],
            vec![span(0, text.len() + 1, 1)],
        ] {
            let mut style = ItemStyle::default();
            style.set_spans(text, &lines, &invalid);
            assert!(!style.has_values());
        }
    }

    #[test]
    fn tier_and_range_are_separate_from_search_bounds() {
        let row = Modifier {
            text: "Adds 2(1-3) to 5(4-6) damage (fire)".into(),
            decorator: Some(crate::data::evaluation::Affix {
                affix: Some("Suffix".into()),
                tier: Some(2),
            }),
            ..Modifier::default()
        };
        assert_eq!(
            ItemStyle::modifier(&row).tier,
            Some(("S2".into(), rgba(122, 175, 241, 255)))
        );
        assert_eq!(concise_roll(&row.text), "Adds 2 to 5 damage (fire)");
        assert_eq!(roll_hint(&row).as_deref(), Some("Range: 1-3, 4-6"));
        assert!(ItemStyle::modifier(&Modifier::default()).tier.is_none());
        assert!(roll_hint(&Modifier::default()).is_none());
    }

    #[test]
    fn clipboard_augmentation_is_display_only() {
        let panel = PanelArtwork::new().unwrap();
        for scale in [0.75, 1., 1.25, 2.] {
            let row = panel.property_row("Armour: 32 (augmented)", &[], false, None, scale);
            assert_eq!(row.lines, ["Armour: 32"]);
            assert_eq!(row.style.runs[0].color, BLUE);
            let projected = panel.property_row("Armour: 38", &[], true, Some(0), scale);
            assert_eq!(projected.style.runs[0].color, BLUE);
            let unknown = panel.property_row("Elemental Damage: 10-13", &[], false, None, scale);
            assert_eq!(unknown.style.runs[0].color, ITEM_VALUE);
        }
    }
}
