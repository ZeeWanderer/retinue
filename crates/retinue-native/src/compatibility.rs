//! File evidence only. These results must not be published as live health.
use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum State {
    Verified,
    Failed,
    Unknown,
    Blocked,
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Check {
    pub id: String,
    pub label: String,
    pub state: State,
    pub detail: String,
}

#[derive(Debug, Default, Serialize, Deserialize)]
#[serde(transparent)]
pub struct Checks(pub Vec<Check>);

impl Checks {
    /// Report one root failure even when several consumers require the same binding.
    pub fn check(
        &mut self,
        id: &str,
        label: &str,
        requires: &[&str],
        result: Result<&str, String>,
    ) {
        self.record(id, label, requires, result, State::Failed)
    }

    /// A resource can be unavailable to this inspector without being absent at runtime.
    pub fn corroborate(
        &mut self,
        id: &str,
        label: &str,
        requires: &[&str],
        result: Result<&str, String>,
    ) {
        self.record(id, label, requires, result, State::Unknown)
    }

    fn record(
        &mut self,
        id: &str,
        label: &str,
        requires: &[&str],
        result: Result<&str, String>,
        failure: State,
    ) {
        let missing = requires.iter().find(|key| {
            !self
                .0
                .iter()
                .any(|c| c.id == **key && c.state == State::Verified)
        });
        let (state, detail) = match (missing, result) {
            (Some(key), _) => (State::Blocked, format!("requires {key}")),
            (_, Ok(detail)) => (State::Verified, detail.to_owned()),
            (_, Err(detail)) => (failure, detail),
        };
        self.0.push(Check {
            id: id.into(),
            label: label.into(),
            state,
            detail,
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn prerequisites_cannot_be_overridden_by_a_consumer() {
        let mut c = Checks::default();
        c.check("root", "Root", &[], Err("ambiguous".into()));
        c.check("child", "Child", &["root"], Ok("present"));
        c.corroborate("file", "Resource", &[], Err("decoder unavailable".into()));
        c.check("other", "Other", &[], Ok("resolved"));
        assert_eq!(
            c.0.iter().map(|c| c.state).collect::<Vec<_>>(),
            [
                State::Failed,
                State::Blocked,
                State::Unknown,
                State::Verified
            ]
        );
    }
}
