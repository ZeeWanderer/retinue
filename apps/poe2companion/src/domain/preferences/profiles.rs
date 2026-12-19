use crate::data::evaluation::Profile;
use serde::{Deserialize, Serialize};

pub const CUSTOM_LIMIT: usize = 8;
pub const SECTIONS: [&str; 10] = [
    "explicit",
    "implicit",
    "pseudo",
    "fractured",
    "desecrated",
    "crafted",
    "enchant",
    "augment",
    "skill",
    "sanctum",
];

pub use crate::data::evaluation::ProfileCategory as Category;

impl Category {
    pub const ALL: [Self; 5] = [
        Self::Nonunique,
        Self::Unique,
        Self::Base,
        Self::Unmodifiable,
        Self::RelicFlask,
    ];

    pub fn name(self) -> &'static str {
        match self {
            Self::Nonunique => "Non-unique",
            Self::Unique => "Unique",
            Self::Base => "Crafting base",
            Self::Unmodifiable => "Unmodifiable",
            Self::RelicFlask => "Relics and flasks",
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Deserialize, Serialize)]
pub struct Rule {
    pub id: Profile,
    pub categories: Vec<Category>,
    pub name: String,
    pub lower: i8,
    pub upper: i8,
    pub copy: bool,
    pub sections: Vec<String>,
}

impl Rule {
    pub fn custom(&self) -> bool {
        matches!(self.id, Profile::Custom(_))
    }

    pub fn label(&self) -> &str {
        if self.custom() {
            &self.name
        } else {
            self.id.label()
        }
    }

    fn preset(id: Profile, categories: Vec<Category>) -> Self {
        Self {
            id,
            categories,
            name: String::new(),
            lower: if id == Profile::Broad { -10 } else { 0 },
            upper: 50,
            copy: id == Profile::Broad,
            sections: if id == Profile::Base {
                vec!["implicit".into(), "fractured".into(), "skill".into()]
            } else {
                vec![]
            },
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Deserialize, Serialize)]
pub struct Profiles {
    pub rules: Vec<Rule>,
    pub defaults: [Profile; 5],
    pub show_hidden: bool,
    next_id: u32,
}

impl Default for Profiles {
    fn default() -> Self {
        use Category::*;
        use Profile::{Base as Craft, Broad, Exact, Quick};
        Self {
            rules: vec![
                Rule::preset(Craft, vec![Base]),
                Rule::preset(Quick, vec![Nonunique, Base]),
                Rule::preset(Exact, vec![Unique, Unmodifiable, RelicFlask]),
                Rule::preset(Broad, Category::ALL.to_vec()),
            ],
            defaults: [Quick, Exact, Craft, Exact, Exact],
            show_hidden: false,
            next_id: 1,
        }
    }
}

impl Profiles {
    pub fn get(&self, profile: Profile) -> Option<&Rule> {
        self.rules.iter().find(|r| r.id == profile)
    }

    pub fn label(&self, profile: Profile) -> &str {
        self.get(profile).map_or(profile.label(), Rule::label)
    }

    pub fn applicable(&self, category: Category) -> impl Iterator<Item = Profile> + '_ {
        self.rules
            .iter()
            .filter(move |r| r.categories.contains(&category))
            .map(|r| r.id)
    }

    pub fn validate(&self) -> Result<(), &'static str> {
        if self.rules.len() > 4 + CUSTOM_LIMIT || self.next_id == 0 {
            return Err("Too many profiles");
        }
        let original = Self::default();
        for preset in &original.rules {
            if self.get(preset.id).is_none() {
                return Err("Missing built-in profile");
            }
        }
        for (index, rule) in self.rules.iter().enumerate() {
            if self.rules[..index].iter().any(|r| {
                r.id == rule.id || r.label().trim().eq_ignore_ascii_case(rule.label().trim())
            }) {
                return Err("Choose a different profile name");
            }
            if rule.categories.len() > Category::ALL.len()
                || rule
                    .categories
                    .iter()
                    .enumerate()
                    .any(|(i, c)| rule.categories[..i].contains(c))
            {
                return Err("Invalid profile categories");
            }
            if let Profile::Custom(id) = rule.id {
                if id == 0
                    || id >= self.next_id
                    || rule.name.trim().is_empty()
                    || !valid_name(&rule.name)
                {
                    return Err("Enter a profile name");
                }
                if !(-50..=49).contains(&rule.lower)
                    || !(-49..=50).contains(&rule.upper)
                    || rule.lower > rule.upper
                {
                    return Err("Invalid modifier range");
                }
                if rule.sections.len() > SECTIONS.len()
                    || rule.sections.iter().enumerate().any(|(i, s)| {
                        !SECTIONS.contains(&s.as_str()) || rule.sections[..i].contains(s)
                    })
                {
                    return Err("Invalid modifier types");
                }
            } else if &Rule::preset(rule.id, rule.categories.clone()) != rule {
                return Err("Invalid built-in profile");
            }
        }
        for category in Category::ALL {
            if !self
                .applicable(category)
                .any(|p| p == self.defaults[category as usize])
            {
                return Err("Each category needs a default profile");
            }
        }
        Ok(())
    }

    pub fn add(&mut self) -> Option<usize> {
        if self.rules.len() == CUSTOM_LIMIT + 4 {
            return None;
        }
        let id = self.next_id;
        self.next_id = id.checked_add(1)?;
        let mut rule = Rule::preset(Profile::Custom(id), vec![Category::Nonunique]);
        rule.name = format!("New profile {id}");
        self.rules.push(rule);
        Some(self.rules.len() - 1)
    }

    pub fn remove(&mut self, index: usize) {
        if !self.rules[index].custom() {
            return;
        }
        self.rules.remove(index);
        self.repair_defaults();
    }

    pub fn repair_defaults(&mut self) {
        for c in Category::ALL {
            let current = self.defaults[c as usize];
            let Some(first) = self.applicable(c).next() else {
                continue;
            };
            if !self.applicable(c).any(|p| p == current) {
                self.defaults[c as usize] = first;
            }
        }
    }

    // Names, ordering and default choices are local UI state.
    pub fn recipes(&self) -> Vec<serde_json::Value> {
        self.rules.iter().filter_map(|r| {
            let Profile::Custom(id) = r.id else { return None; };
            Some(serde_json::json!({"id":id,"lower":r.lower,"upper":r.upper,"sections":r.sections}))
        }).collect()
    }
}

pub fn valid_name(text: &str) -> bool {
    text.chars().count() <= 32 && !text.chars().any(char::is_control)
}
