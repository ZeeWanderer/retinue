use super::Offer;
use crate::data::evaluation::ListingRate;
use std::{
    collections::{BTreeMap, BTreeSet, VecDeque},
    time::{Duration, Instant},
};

const HISTORY: usize = 128;
const QUOTES: [(&str, &str); 4] = [
    ("exalted", "Exalted"),
    ("chaos", "Chaos"),
    ("annul", "Annulment"),
    ("divine", "Divine"),
];

#[derive(Clone, Debug, PartialEq)]
pub(crate) struct FinishedTrade {
    pub sale: bool,
    pub item: String,
    pub price: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct Request {
    pub league: String,
    pub currencies: Vec<String>,
    started: Instant,
}

#[derive(Default, Debug, Clone, Copy)]
pub(crate) struct Totals {
    pub count: usize,
    pub valued: usize,
    pub earned: f64,
    pub spent: f64,
}

#[derive(Default)]
struct Basket {
    count: usize,
    amounts: Vec<f64>,
}

#[derive(Default)]
pub(crate) struct Ledger {
    pub history: VecDeque<FinishedTrade>,
    pub league: String,
    pub totals: Totals,
    // A bulk price is a basket. If even one leg is missing, exclude the
    // entire price. Group identical sets of units to outlive row eviction.
    groups: BTreeMap<(bool, Vec<String>), Basket>,
    labels: BTreeSet<String>,
    quote: usize,
    factors: BTreeMap<String, f64>,
    pending: Option<Request>,
    refresh: Option<Instant>,
}

fn parse(price: &str) -> Option<BTreeMap<String, f64>> {
    let mut terms = BTreeMap::new();
    for part in price.split(", ") {
        let (number, label) = part.trim().split_once(char::is_whitespace)?;
        let label = label.trim();
        if label.is_empty()
            || label.len() > 128
            || label.contains(char::is_control)
            || terms.len() >= 8
            || number.matches([',', '.']).count() > 1
            || !number
                .chars()
                .all(|c| c.is_ascii_digit() || matches!(c, ',' | '.'))
        {
            return None;
        }
        // A comma followed by three digits can be a thousands separator.
        if number
            .split_once(',')
            .is_some_and(|(a, b)| a != "0" && b.len() == 3)
        {
            return None;
        }
        let n = number.replace(',', ".").parse::<f64>().ok()?;
        if !(n > 0. && n <= 1e12) {
            return None;
        }
        *terms.entry(label.to_owned()).or_default() += n;
    }
    Some(terms)
}

impl Ledger {
    pub fn record(&mut self, offer: &Offer) {
        self.history.truncate(HISTORY - 1);
        self.history.push_front(FinishedTrade {
            sale: offer.incoming,
            item: offer.item.clone(),
            price: offer.price.clone(),
        });
        self.totals.count += 1;
        if self.league.is_empty() {
            self.league.clone_from(&offer.league);
        }
        if self.league != offer.league || self.league.is_empty() || self.league.len() > 256 {
            return;
        }
        let Some(price) = offer.price.as_deref().and_then(parse) else {
            return;
        };
        let (labels, amounts): (Vec<_>, Vec<_>) = price.into_iter().unzip();
        let key = (offer.incoming, labels);
        let new = key.1.iter().filter(|s| !self.labels.contains(*s)).count();
        if self.labels.len() + new > 127
            || (self.groups.len() >= 256 && !self.groups.contains_key(&key))
        {
            return;
        }
        if new != 0 {
            self.labels.extend(key.1.iter().cloned());
            self.refresh = None;
            self.pending = None;
        }
        let group = self.groups.entry(key).or_insert_with(|| Basket {
            count: 0,
            amounts: vec![0.; amounts.len()],
        });
        group.count += 1;
        for (sum, n) in group.amounts.iter_mut().zip(amounts) {
            *sum += n;
        }
        self.revalue();
    }

    pub fn unit(&self) -> &'static str {
        QUOTES[self.quote].1
    }
    pub fn cycle(&mut self) {
        self.quote = (self.quote + 1) % QUOTES.len();
        self.factors.clear();
        self.pending = None;
        self.refresh = None;
        self.revalue();
    }
    pub fn loading(&self) -> bool {
        self.pending.is_some()
    }

    pub fn request(&mut self, now: Instant) -> Option<Request> {
        let quote = QUOTES[self.quote].0;
        if self.pending.is_some()
            || self.refresh.is_some_and(|t| t > now)
            || self.labels.iter().all(|label| label == quote)
        {
            return None;
        }
        let currencies = std::iter::once(quote.to_owned())
            .chain(
                self.labels
                    .iter()
                    .filter(|label| label.as_str() != quote)
                    .cloned(),
            )
            .collect();
        let request = Request {
            league: self.league.clone(),
            currencies,
            started: now,
        };
        self.pending = Some(request.clone());
        Some(request)
    }

    pub fn priced(&mut self, request: Request, rates: Vec<ListingRate>, now: Instant) {
        if self.pending.as_ref() != Some(&request) {
            return;
        }
        self.pending = None;
        self.factors = rates
            .into_iter()
            .filter(|rate| {
                self.labels.contains(&rate.currency) && rate.factor.is_finite() && rate.factor > 0.
            })
            .map(|rate| (rate.currency, rate.factor))
            .collect();
        self.refresh =
            Some(now + Duration::from_secs(if self.factors.is_empty() { 60 } else { 300 }));
        self.revalue();
    }

    fn revalue(&mut self) {
        let mut totals = Totals {
            count: self.totals.count,
            ..Default::default()
        };
        for ((sale, labels), group) in &self.groups {
            let value: Option<f64> = labels
                .iter()
                .zip(&group.amounts)
                .map(|(label, n)| {
                    if label == QUOTES[self.quote].0 {
                        Some(*n)
                    } else {
                        self.factors.get(label).map(|f| n * f)
                    }
                })
                .sum();
            if let Some(n) = value.filter(|n| n.is_finite()) {
                totals.valued += group.count;
                if *sale {
                    totals.earned += n;
                } else {
                    totals.spent += n;
                }
            }
        }
        self.totals = totals;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn trade(sale: bool, price: &str) -> Offer {
        Offer {
            incoming: sale,
            league: "Standard".into(),
            item: "Silver Ring".into(),
            player: "TestPlayer".into(),
            location: None,
            price: Some(price.into()),
            outgoing_request: None,
        }
    }
    fn rate(label: &str, factor: f64) -> ListingRate {
        ListingRate {
            currency: label.into(),
            factor,
        }
    }

    #[test]
    fn basket_is_all_or_nothing_and_requests_contain_only_units_and_league() {
        let now = Instant::now();
        let mut l = Ledger::default();
        l.record(&trade(true, "1,5 Divine Orb, 2 exalted"));
        l.record(&trade(false, "10 exalted"));
        l.record(&trade(true, "2 Divine Orb, 3 Unknown"));
        l.record(&trade(true, "1,000 Divine Orb"));
        l.record(&Offer {
            league: "Hardcore".into(),
            ..trade(true, "1 exalted")
        });
        l.record(&Offer {
            price: None,
            ..trade(true, "")
        });
        let query = l.request(now).unwrap();
        assert_eq!(query.currencies, ["exalted", "Divine Orb", "Unknown"]);
        assert!(l.request(now).is_none());
        l.priced(
            query,
            vec![rate("Divine Orb", 50.), rate("Unknown", f64::NAN)],
            now,
        );
        let t = l.totals;
        assert_eq!((t.count, t.valued, t.earned, t.spent), (6, 2, 77., 10.));
        assert!(l.request(now + Duration::from_secs(299)).is_none());
        assert!(l.request(now + Duration::from_secs(300)).is_some());
    }

    #[test]
    fn stale_units_and_late_results_do_not_change_the_selected_quote() {
        let now = Instant::now();
        let mut l = Ledger::default();
        l.record(&trade(true, "2 divine"));
        let old = l.request(now).unwrap();
        l.cycle();
        assert_eq!(l.unit(), "Chaos");
        let q = l.request(now).unwrap();
        l.priced(old, vec![rate("divine", 120.)], now);
        assert!(l.loading());
        assert_eq!(l.totals.valued, 0);
        l.priced(q, vec![], now);
        assert!(!l.loading());
        assert!(l.request(now + Duration::from_secs(59)).is_none());
        l.cycle();
        l.cycle();
        assert_eq!(l.unit(), "Divine");
        assert_eq!(l.totals.earned, 2.);
        assert!(l.request(now).is_none());
    }

    #[test]
    fn totals_outlive_details_and_do_not_need_identical_unit_quotes() {
        let mut l = Ledger::default();
        for _ in 0..HISTORY + 3 {
            l.record(&trade(true, "5 exalted"));
        }
        assert_eq!(l.history.len(), HISTORY);
        assert_eq!(l.totals.valued, HISTORY + 3);
        assert_eq!(l.totals.earned, ((HISTORY + 3) * 5) as f64);
        assert!(l.request(Instant::now()).is_none());
    }
}
