use serde::{Deserialize, Serialize};

const SITE: &str = "https://pathofexile2.com";
const RESULT: &str = "https://www.pathofexile.com/trade2/";

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub(crate) enum TradeLanguage {
    Portuguese,
    Russian,
    Thai,
    German,
    French,
    Spanish,
    Japanese,
    Turkish,
    #[default]
    #[serde(other)]
    English,
}

impl TradeLanguage {
    pub const ALL: [Self; 9] = [
        Self::English,
        Self::French,
        Self::German,
        Self::Japanese,
        Self::Portuguese,
        Self::Russian,
        Self::Spanish,
        Self::Thai,
        Self::Turkish,
    ];

    pub fn label(self) -> &'static str {
        self.route().0
    }

    fn route(self) -> (&'static str, &'static str) {
        match self {
            Self::English => ("English", "/trade/"),
            Self::French => ("French", "/fr/trade/"),
            Self::German => ("German", "/de/trade/"),
            Self::Japanese => ("Japanese", "/jp/trade/"),
            Self::Portuguese => ("Portuguese (BR)", "/br/trade/"),
            Self::Russian => ("Russian", "/ru/trade/"),
            Self::Spanish => ("Spanish", "/es/trade/"),
            Self::Thai => ("Thai", "/th/trade/"),
            Self::Turkish => ("Turkish", "/tr/trade/"),
        }
    }

    pub fn live(self, result: &str) -> Option<(String, String)> {
        use sha2::{Digest, Sha256};
        let url = self.localize(result)?;
        let search = site_path(&url)?.strip_prefix("search/poe2/")?;
        let key = format!("{:x}", Sha256::digest(search.as_bytes()));
        Some((format!("{url}/live"), key))
    }

    // Result IDs and encoded queries have different origins but identical trade paths.
    pub fn localize(self, url: &str) -> Option<String> {
        let path = url.strip_prefix(RESULT).or_else(|| site_path(url))?;
        valid_trade_path(path).then(|| format!("{SITE}{}{path}", self.route().1))
    }
}

fn site_path(url: &str) -> Option<&str> {
    let path = url.strip_prefix(SITE)?;
    TradeLanguage::ALL
        .into_iter()
        .find_map(|lang| path.strip_prefix(lang.route().1))
}

pub(super) fn is_trade_url(url: &str) -> bool {
    site_path(url).is_some_and(|path| {
        valid_trade_path(path)
            || (path.starts_with("search/")
                && path.strip_suffix("/live").is_some_and(valid_trade_path))
    })
}

fn valid_trade_path(path: &str) -> bool {
    let mut parts = path.split('/');
    let (Some("search" | "exchange"), Some("poe2"), Some(league), Some(token), None) = (
        parts.next(),
        parts.next(),
        parts.next(),
        parts.next(),
        parts.next(),
    ) else {
        return false;
    };
    let safe = |b: u8| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_');
    if matches!(league, "" | "." | "..") || token.is_empty() || !token.bytes().all(safe) {
        return false;
    }
    let mut bytes = league.bytes();
    while let Some(b) = bytes.next() {
        if b == b'%' {
            let Some(hex) = bytes.next().zip(bytes.next()) else {
                return false;
            };
            if !hex.0.is_ascii_hexdigit()
                || !hex.1.is_ascii_hexdigit()
                || matches!(hex, (b'2', b'e' | b'E' | b'f' | b'F') | (b'5', b'c' | b'C'))
            {
                return false;
            }
        } else if !safe(b) && !matches!(b, b'.' | b'~') {
            return false;
        }
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::domain::preferences::Preferences;

    #[test]
    fn applies_only_the_browser_language_to_results_and_exports() {
        for (lang, prefix) in TradeLanguage::ALL
            .into_iter()
            .zip(["", "/fr", "/de", "/jp", "/br", "/ru", "/es", "/th", "/tr"])
        {
            for kind in ["search", "exchange"] {
                let path = format!("{kind}/poe2/Conquerors%20of%20Wraeclast/A0b_x-1");
                let result = lang.localize(&format!("{RESULT}{path}")).unwrap();
                let export = lang.localize(&format!("{SITE}/trade/{path}")).unwrap();
                assert_eq!(result, format!("{SITE}{prefix}/trade/{path}"));
                assert_eq!(result, export);
                assert!(is_trade_url(&result));
                assert_eq!(
                    TradeLanguage::English.localize(&result).unwrap(),
                    format!("{SITE}/trade/{path}")
                );
            }
        }
    }

    #[test]
    fn live_links_are_item_only_and_keyed_by_league_and_id_not_locale() {
        let item = format!("{RESULT}search/poe2/Trade%20League/ABC123");
        let (url, key) = TradeLanguage::German.live(&item).unwrap();
        assert_eq!(
            url,
            format!("{SITE}/de/trade/search/poe2/Trade%20League/ABC123/live")
        );
        assert!(is_trade_url(&url));
        assert_eq!(key, TradeLanguage::English.live(&item).unwrap().1);
        assert_ne!(
            key,
            TradeLanguage::English
                .live(&item.replace("Trade", "Other"))
                .unwrap()
                .1
        );
        assert!(TradeLanguage::English.live(&url).is_none());
        assert!(
            TradeLanguage::English
                .live(&item.replace("search", "exchange"))
                .is_none()
        );
        assert!(!is_trade_url(&url.replace("search", "exchange")));
        assert!(!is_trade_url(&format!("{url}/live")));
    }

    #[test]
    fn browser_opener_accepts_only_known_trade_destinations() {
        for path in [
            ".example/trade/search/poe2/A/B",
            "@example.org/trade/search/poe2/A/B",
            "/xx/trade/search/poe2/A/B",
            "/trade/search/poe/A/B",
            "/trade/search/poe2//B",
            "/trade/search/poe2/A/B/C",
            "/trade/search/poe2/A/B?q=test",
            "/trade/search/poe2/A/B#test",
            "/trade/search/poe2/A\\B/C",
            "/trade/search/poe2/../B",
            "/trade/search/poe2/A/",
            "/trade/search/poe2/%2E%2e/B",
            "/trade/search/poe2/%/B",
        ] {
            let url = format!("{SITE}{path}");
            assert!(!is_trade_url(&url));
            assert_eq!(TradeLanguage::German.localize(&url), None);
        }
    }

    #[test]
    fn language_round_trips_without_resetting_older_or_newer_preferences() {
        for field in ["", r#","trade_language":"unknown""#] {
            let mut prefs: Preferences =
                serde_json::from_str(&format!(r#"{{"league":"Standard"{field}}}"#)).unwrap();
            assert_eq!(prefs.league, "Standard");
            assert_eq!(prefs.trade_language, TradeLanguage::English);
            prefs.trade_language = TradeLanguage::Japanese;
            let saved = serde_json::to_value(&prefs).unwrap();
            let loaded: Preferences = serde_json::from_value(saved).unwrap();
            assert_eq!(loaded.trade_language, TradeLanguage::Japanese);
        }
    }
}
