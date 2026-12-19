use super::Offer;
use serde::{Deserialize, Serialize};

pub(crate) const LIMIT: usize = 8;
pub(crate) const LENGTH: usize = 256;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub(crate) enum Quick {
    Wait,
    Interested,
    Sold,
    Thanks,
}

impl Quick {
    pub const ALL: [Self; 4] = [Self::Wait, Self::Interested, Self::Sold, Self::Thanks];

    pub fn title(self) -> &'static str {
        match self {
            Self::Wait => "Wait",
            Self::Interested => "Interested?",
            Self::Sold => "Sold",
            Self::Thanks => "Thanks",
        }
    }

    pub fn original(self) -> &'static str {
        match self {
            Self::Wait => "I'm in {area}. Can you wait a moment?",
            Self::Interested => "Still interested in {itemname} for {price}?",
            Self::Sold => "Sorry, {itemname} has sold.",
            Self::Thanks => "Thank you, {trader}!",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub(crate) enum Group {
    Quick,
    Incoming,
    Outgoing,
}

impl Group {
    pub fn direction(incoming: bool) -> Self {
        if incoming {
            Self::Incoming
        } else {
            Self::Outgoing
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub(crate) struct Replies {
    quick: [String; 4],
    incoming: Vec<String>,
    outgoing: Vec<String>,
}

impl Default for Replies {
    fn default() -> Self {
        Self {
            quick: Quick::ALL.map(|q| q.original().into()),
            incoming: vec![],
            outgoing: vec![],
        }
    }
}

pub fn valid_input(text: &str) -> bool {
    text.chars().count() <= LENGTH && !text.chars().any(char::is_control)
}

pub(crate) fn read<'de, D: serde::Deserializer<'de>>(data: D) -> Result<Replies, D::Error> {
    let raw = serde_json::Value::deserialize(data)?;
    Ok(serde_json::from_value::<Replies>(raw)
        .ok()
        .filter(|book| {
            [Group::Quick, Group::Incoming, Group::Outgoing]
                .into_iter()
                .all(|group| {
                    let items = book.entries(group);
                    items.len() <= LIMIT
                        && items.iter().all(|s| valid_input(s) && !s.trim().is_empty())
                })
        })
        .unwrap_or_default())
}

impl Replies {
    pub fn entries(&self, group: Group) -> &[String] {
        match group {
            Group::Quick => &self.quick,
            Group::Incoming => &self.incoming,
            Group::Outgoing => &self.outgoing,
        }
    }

    pub fn custom_mut(&mut self, group: Group) -> Option<&mut Vec<String>> {
        match group {
            Group::Quick => None,
            Group::Incoming => Some(&mut self.incoming),
            Group::Outgoing => Some(&mut self.outgoing),
        }
    }

    pub fn set(&mut self, group: Group, index: usize, value: &str) -> Result<(), String> {
        let text = value.trim();
        if text.is_empty() || !valid_input(value) {
            return Err(format!("Use one line of 1 to {LENGTH} characters"));
        }
        if let Some(items) = self.custom_mut(group) {
            if index == items.len() && index < LIMIT {
                items.push(text.into());
                return Ok(());
            }
            *items.get_mut(index).ok_or("Reply unavailable")? = text.into();
        } else {
            *self.quick.get_mut(index).ok_or("Reply unavailable")? = text.into();
        }
        Ok(())
    }

    pub fn quick(&self, kind: Quick, incoming: bool) -> Option<&str> {
        (incoming || kind == Quick::Thanks).then_some(self.quick[kind as usize].as_str())
    }
}

#[derive(Default)]
pub(crate) struct Context {
    pub area: String,
    pub player: String,
}

impl Context {
    // Expand the template once. Text from a whisper is never itself a template.
    pub fn expand(&self, text: &str, offer: &Offer) -> String {
        let mut result = String::with_capacity(text.len());
        let mut rest = text;
        while let Some((prefix, tail)) = rest.split_once('{') {
            result.push_str(prefix);
            let Some((key, after)) = tail.split_once('}') else {
                result.push('{');
                result.push_str(tail);
                return result;
            };
            let value = match key {
                "trader" => &offer.player,
                "itemname" => &offer.item,
                "price" => offer.price.as_deref().unwrap_or("N/A"),
                "area" => &self.area,
                "player" => &self.player,
                _ => {
                    result.push('{');
                    rest = tail;
                    continue;
                }
            };
            result.push_str(if value.is_empty() { "N/A" } else { value });
            rest = after;
        }
        result.push_str(rest);
        result
    }
}
