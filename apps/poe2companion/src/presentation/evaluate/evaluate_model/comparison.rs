use super::*;
use std::collections::BTreeMap;

#[derive(Default)]
pub(super) struct Comparison {
    request: Option<RateRequest>,
    factors: BTreeMap<String, f64>,
}

impl EvaluateModel {
    // Called only when the loaded rows change, never from the paint loop.
    pub fn comparison_request(&mut self) -> Option<RateRequest> {
        let results = self.results.as_ref()?;
        if self.results_stale || self.exchange_id().is_some() || self.exchange_editor().is_some() {
            return None;
        }
        let mut counts = BTreeMap::<&str, (usize, usize)>::new();
        for row in &results.listings {
            if row.lot.is_some() || row.currency.is_empty() {
                return None;
            }
            let (count, first) = counts
                .entry(&row.currency)
                .or_insert((0, row.fetched_index));
            *count += 1;
            *first = (*first).min(row.fetched_index);
        }
        if !(2..=128).contains(&counts.len()) {
            self.restore_order();
            self.comparison = Comparison::default();
            return None;
        }
        let popular = counts
            .iter()
            .max_by_key(|(_, (count, first))| (*count, std::cmp::Reverse(*first)))?
            .0;
        let currencies = std::iter::once(popular.to_string())
            .chain(
                counts
                    .keys()
                    .filter(|id| *id != popular)
                    .map(|id| id.to_string()),
            )
            .collect();
        let request = RateRequest {
            generation: self.generation,
            search_id: results.search_id.clone(),
            currencies,
        };
        if self.comparison.request.as_ref() == Some(&request) {
            self.rank_prices();
            return None;
        }
        self.restore_order();
        self.comparison = Comparison {
            request: Some(request.clone()),
            ..Default::default()
        };
        Some(request)
    }

    pub fn compared(&mut self, request: RateRequest, rates: Vec<ListingRate>) {
        if request.generation != self.generation
            || self.results_stale
            || self.comparison.request.as_ref() != Some(&request)
        {
            return;
        }
        self.comparison.factors = rates
            .into_iter()
            .filter(|r| r.factor.is_finite() && r.factor > 0.)
            .map(|r| (r.currency, r.factor))
            .collect();
        self.rank_prices();
    }

    fn restore_order(&mut self) {
        if !self.comparison.factors.is_empty()
            && let Some(results) = &mut self.results
        {
            results
                .listings
                .sort_unstable_by_key(|row| row.fetched_index);
        }
    }

    fn rank_prices(&mut self) {
        let factors = &self.comparison.factors;
        let Some(results) = &mut self.results else {
            return;
        };
        if self.sort != ListingSort::Price
            || factors.is_empty()
            || results.listings.iter().any(|r| {
                !factors
                    .get(&r.currency)
                    .is_some_and(|factor| (r.amount * factor).is_finite())
            })
        {
            return;
        }
        let descending = self.descending;
        results.listings.sort_by_cached_key(|row| {
            // All prices are positive, so the float bit pattern orders them numerically.
            let bits = (row.amount * factors[&row.currency]).to_bits();
            (if descending { !bits } else { bits }, row.fetched_index)
        });
    }

    pub fn equivalent(&self, row: &Listing) -> Option<(&str, f64)> {
        let target = self.comparison.request.as_ref()?.currencies.first()?;
        if row.currency == *target || !self.comparison.factors.contains_key(target) {
            return None;
        }
        let amount = row.amount * self.comparison.factors.get(&row.currency)?;
        (amount.is_finite() && amount > 0.).then_some((target, amount))
    }
}
