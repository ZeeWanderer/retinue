//! Untimed, positional attribution. Insertions and reorders can change every
//! following pair; this deliberately does not try to infer authored identities.
use super::{CanvasInk, Command, Draw, Entry};
use std::collections::BTreeMap;

impl CanvasInk {
    pub fn leaf_edits(&self, next: &Self) -> BTreeMap<&'static str, BTreeMap<&'static str, usize>> {
        let mut counts = BTreeMap::new();
        for i in 0..self.entries.len().max(next.entries.len()) {
            let (a, b) = (self.entries.get(i), next.entries.get(i));
            let kind = match &b.or(a).unwrap().draw {
                Draw::Text(..) => "text",
                Draw::Primitive(Command::Image { .. }) => "image",
                Draw::Primitive(Command::Fill { .. }) => "fill",
                Draw::Primitive(Command::Outline { .. }) => "outline",
                Draw::Primitive(_) => "other",
            };
            let effect = match (a, b) {
                (Some(a), Some(b)) => classify(a, b),
                (None, _) => "inserted",
                (_, None) => "removed",
            };
            *counts
                .entry(kind)
                .or_insert_with(BTreeMap::new)
                .entry(effect)
                .or_default() += 1;
        }
        counts
    }
}

fn classify(a: &Entry, b: &Entry) -> &'static str {
    let clip = a.clip != b.clip;
    let positioned = match (&a.draw, &b.draw) {
        (Draw::Text(p, Ok(x), c), Draw::Text(q, Ok(y), d)) if x.same_glyphs(y) && c == d => p != q,
        (Draw::Primitive(x), Draw::Primitive(y)) if x == y => false,
        (
            Draw::Primitive(Command::Fill {
                radius: r,
                color: c,
                ..
            }),
            Draw::Primitive(Command::Fill {
                radius: s,
                color: d,
                ..
            }),
        ) if (r, c) == (s, d) => return "rectangle geometry",
        (
            Draw::Primitive(Command::Image {
                image: i, fit: f, ..
            }),
            Draw::Primitive(Command::Image {
                image: j, fit: g, ..
            }),
        ) if (i, f) == (j, g) => return "image geometry",
        _ => return "changed operation",
    };
    match (positioned, clip) {
        (true, true) => "placement and clip",
        (true, false) => "placement",
        (false, true) => "clip",
        (false, false) => "identical",
    }
}
