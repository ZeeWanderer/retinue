use super::*;

pub(super) enum Plaque {
    Value,
    Error,
}

pub(super) fn plaque(p: &mut Canvas, rect: Rect, kind: Plaque, s: f32) {
    let (border, background) = match kind {
        Plaque::Value => (rgba(49, 48, 42, 255), rgba(22, 21, 18, 255)),
        // The 80% source fill composites over the window, not over its border.
        Plaque::Error => (rgba(115, 113, 94, 255), rgba(39, 38, 34, 255)),
    };
    surface(p, rect, px(4, s), border, background, u(s));
}

pub(super) fn estimate_height(model: &EvaluateModel) -> f32 {
    if let Some(estimate) = &model.estimate {
        if model.exchange_id().is_some() {
            return if estimate.source_league.is_some() {
                64.0
            } else {
                48.0
            };
        }
        if model.expanded_estimate {
            let rows = estimate.suggested_filters.len() + estimate.lowering_filters.len();
            let action = if estimate.suggested_filters.is_empty() {
                0.0
            } else {
                26.0
            };
            return 65.0 + rows.max(1) as f32 * 16.0 + action;
        }
    }
    if model.predicting {
        64.0
    } else if model
        .estimate
        .as_ref()
        .is_some_and(|e| e.uncertainty.is_some())
    {
        63.0
    } else if model.estimate.is_some() {
        49.0
    } else {
        0.0
    }
}

fn trend(estimate: &crate::data::evaluation::Estimate) -> Option<(f64, Vec<(f64, f64)>)> {
    let times = &estimate.sample_times;
    let prices = &estimate.history;
    if prices.len() < 2
        || prices.len() != times.len()
        || prices.iter().any(|p| !p.is_finite() || *p <= 0.0)
        || times.windows(2).any(|t| t[0] >= t[1])
    {
        return None;
    }
    let duration = (times.last()? - times[0]) as f64;
    let low = prices.iter().copied().fold(f64::INFINITY, f64::min);
    let high = prices.iter().copied().fold(0.0, f64::max);
    let change = (prices.last()? / prices[0] - 1.) * 100.;
    if !change.is_finite() {
        return None;
    }
    let points = times
        .iter()
        .zip(prices)
        .map(|(time, price)| {
            let x = (time - times[0]) as f64 / duration;
            let y = if high == low {
                0.5
            } else {
                (high - price) / (high - low)
            };
            (x, y)
        })
        .collect();
    Some((change, points))
}

#[test]
fn history_uses_sample_times_and_omits_unusable_series() {
    let mut quote = crate::data::evaluation::Estimate {
        history: vec![2., 3., 4.],
        sample_times: vec![100, 110, 140],
        ..Default::default()
    };
    let (change, points) = trend(&quote).unwrap();
    assert_eq!(change, 100.);
    assert_eq!(points[1], (0.25, 0.5));
    quote.history.fill(3.);
    assert_eq!(trend(&quote).unwrap().1[0], (0., 0.5));
    quote.sample_times[1] = 100;
    assert!(trend(&quote).is_none());
    quote.sample_times.pop();
    assert!(trend(&quote).is_none());
    quote.history.truncate(1);
    quote.sample_times.truncate(1);
    assert!(trend(&quote).is_none());
}

fn reliability(confidence: f64) -> (&'static str, [u8; 4]) {
    let label = if confidence >= 90.0 {
        "Very High"
    } else if confidence >= 70.0 {
        "High"
    } else if confidence >= 50.0 {
        "Moderate"
    } else if confidence >= 30.0 {
        "Low"
    } else {
        "Very Low"
    };
    let color = if confidence >= 70.0 {
        rgba(47, 208, 59, 255)
    } else if confidence >= 50.0 {
        rgba(203, 201, 191, 255)
    } else if confidence >= 30.0 {
        rgba(253, 121, 7, 255)
    } else {
        rgba(232, 13, 13, 255)
    };
    (label, color)
}

impl PanelArtwork {
    pub(super) fn paint_estimate(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        model: &EvaluateModel,
        s: f32,
        phase: f32,
    ) {
        plaque(p, rect, Plaque::Value, s);
        if let (Some(_), Some(estimate)) = (model.exchange_id(), &model.estimate) {
            self.paint_history(p, rect, model, estimate, s);
            return;
        }
        let title_width = text_width(&self.ui, "Estimated Value", 12.0 * s).ceil() as u32;
        let title = Rect {
            x: rect.x + (rect.width - title_width - px(16, s)) / 2,
            y: rect.y + px(7, s),
            width: title_width,
            height: px(12, s),
        };
        p.draw_text_vertically_centered(
            &self.ui,
            TextLine::new(title.x, title.y, title.height),
            12.0 * s,
            "Estimated Value",
            MUTED,
        );
        let info = Rect {
            x: title.x + title.width + px(4, s),
            width: px(12, s),
            ..title
        };
        if !model.predicting {
            let x = f64::from(info.x + info.width / 2);
            let y = f64::from(info.y + info.height / 2);
            let dy = if model.expanded_estimate { -1.5 } else { 1.5 } * f64::from(s);
            for dx in [-3., 3.] {
                p.draw_line(
                    (x + dx * f64::from(s), y - dy),
                    (x, y + dy),
                    f64::from(s),
                    MUTED,
                );
            }
            self.hits.push(Hit {
                target: Target::EstimateInfo,
                rect: Rect {
                    width: title.width + px(16, s),
                    ..title
                },
            });
        }
        let value = Rect {
            y: rect.y + px(23, s),
            height: px(if model.predicting { 20 } else { 19 }, s),
            ..rect
        };
        self.hits.push(Hit {
            target: Target::EstimateAmount,
            rect: value,
        });
        let detail = Rect {
            y: rect.y + px(if model.predicting { 46 } else { 44 }, s),
            height: px(12, s),
            ..rect
        };
        if model.predicting {
            let skeleton = rgba(49, 48, 42, (255.0 * (1.0 - 0.6 * phase)) as u8);
            p.fill_rounded_rect(
                value.x + (value.width - px(60, s)) / 2,
                value.y + px(4, s),
                px(60, s),
                px(12, s),
                px(3, s),
                skeleton,
            );
            let range_width = text_width(&self.ui, "Range:", 10.0 * s);
            let reliability_width = text_width(&self.ui, "Reliability:", 10.0 * s);
            let mut x = detail.x as f32
                + (detail.width as f32 - range_width - reliability_width - 72.0 * s) / 2.0;
            for (label, width, placeholder) in [
                ("Range:", range_width, 40),
                ("Reliability:", reliability_width, 20),
            ] {
                p.draw_text_vertically_centered(
                    &self.ui,
                    TextLine::new(x.round() as u32, detail.y, detail.height),
                    10.0 * s,
                    label,
                    MUTED,
                );
                x += width + 2.0 * s;
                p.fill_rounded_rect(
                    x.round() as u32,
                    detail.y + px(2, s),
                    px(placeholder, s),
                    px(7, s),
                    px(3, s),
                    skeleton,
                );
                x += (placeholder as f32 + 8.0) * s;
            }
            return;
        }
        let Some(estimate) = &model.estimate else {
            return;
        };
        let amount = number((estimate.amount * 100.0).round() / 100.0);
        if self.price_icon(&estimate.currency, s) {
            let amount_width = text_width(&self.ui_bold, &amount, 16.0 * s).ceil() as u32;
            let width = amount_width + px(37, s);
            let x = value.x + value.width.saturating_sub(width) / 2;
            self.artwork.icon(
                p,
                Rect {
                    x,
                    y: value.y + px(1, s),
                    width: px(9, s),
                    height: px(16, s),
                },
                "estimate-approximation",
                false,
            );
            p.draw_text_vertically_centered(
                &self.ui_bold,
                TextLine::new(x + px(13, s), value.y, value.height),
                16.0 * s,
                &amount,
                INK,
            );
            self.currency_icon(
                p,
                &estimate.currency,
                Rect {
                    x: x + px(17, s) + amount_width,
                    y: value.y,
                    width: px(20, s),
                    height: px(20, s),
                },
                s,
            );
        } else {
            self.plaque_line(
                p,
                value,
                &[
                    ("\u{2248}", 16.0, rgba(203, 201, 191, 255), true),
                    (&amount, 16.0, INK, true),
                    (&estimate.currency, 16.0, rgba(203, 201, 191, 255), false),
                ],
                4.0,
                s,
            );
        }
        if let Some(range) = &estimate.uncertainty {
            let (label, color) = reliability(range.confidence);
            let bounds = format!(
                "{}\u{2013}{}{}",
                number((range.low * 100.0).round() / 100.0),
                number((range.high * 100.0).round() / 100.0),
                crate::domain::currency::abbreviation(&estimate.currency)
            );
            self.plaque_line(
                p,
                detail,
                &[
                    ("Range:", 10.0, MUTED, false),
                    (&bounds, 10.0, rgba(203, 201, 191, 255), true),
                    ("  Reliability:", 10.0, MUTED, false),
                    (label, 10.0, color, true),
                ],
                2.0,
                s,
            );
        }
        if model.expanded_estimate {
            self.paint_factors(p, rect, model, estimate, s);
        }
    }

    fn paint_factors(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        model: &EvaluateModel,
        estimate: &crate::data::evaluation::Estimate,
        s: f32,
    ) {
        let Some(evaluation) = &model.evaluation else {
            return;
        };
        let mut i = 0;
        for (prefix, ids, color) in [
            ("+", &estimate.suggested_filters, rgba(121, 193, 116, 255)),
            ("-", &estimate.lowering_filters, rgba(227, 131, 109, 255)),
        ] {
            for id in ids {
                let Some(row) = evaluation
                    .item
                    .modifiers
                    .iter()
                    .find(|m| m.supported && m.id.as_ref() == Some(id))
                else {
                    continue;
                };
                let line = Rect {
                    y: rect.y + px(60 + i * 16, s),
                    height: px(16, s),
                    ..rect
                };
                self.label(
                    p,
                    line,
                    &format!("{prefix}  {}", row.text),
                    11.0 * s,
                    color,
                    true,
                );
                i += 1;
            }
        }
        if i == 0 {
            let message = if model.details_pending {
                "Loading estimate details..."
            } else {
                "Estimate details unavailable"
            };
            self.label(
                p,
                Rect {
                    y: rect.y + px(60, s),
                    height: px(16, s),
                    ..rect
                },
                message,
                11.0 * s,
                MUTED,
                false,
            );
        } else if !estimate.suggested_filters.is_empty() {
            let button = Rect {
                y: rect.y + px(62 + i * 16, s),
                height: px(22, s),
                ..rect
            };
            self.label(p, button, "Apply suggested filters", 12.0 * s, INK, false);
            self.hits.push(Hit {
                target: Target::ApplySuggestions,
                rect: button,
            });
        }
    }

    fn paint_history(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        model: &EvaluateModel,
        estimate: &crate::data::evaluation::Estimate,
        s: f32,
    ) {
        let count = f64::from(model.exchange_quantity());
        let price = estimate.amount;
        if !price.is_finite() || price <= 0.0 {
            return;
        }
        let quantity = if count * price < 1.0 {
            1.0 / price
        } else {
            count
        };
        let row = Rect {
            height: px(48, s),
            ..rect
        };
        self.hits.push(Hit {
            target: Target::EstimateAmount,
            rect,
        });
        let trend = trend(estimate);
        let ratio = if trend.is_some() {
            cell(row, 0.08, 0.49)
        } else {
            cell(row, 0.18, 0.82)
        };
        let breakdown = count > 1. && count * price >= 1.;
        let value = if breakdown {
            Rect {
                y: ratio.y + px(5, s),
                height: px(22, s),
                ..ratio
            }
        } else {
            ratio
        };
        self.exchange_price(
            p,
            value,
            &format!(
                "{}  \u{2194}  {}",
                number(quantity),
                number(quantity * price)
            ),
            &estimate.currency,
            INK,
            s,
            true,
        );
        if breakdown {
            self.label(
                p,
                Rect {
                    y: ratio.y + px(28, s),
                    height: px(15, s),
                    ..ratio
                },
                &format!("{}  \u{00d7}  {}", number(count), number(price)),
                12.0 * s,
                MUTED,
                false,
            );
        }
        if let Some((change, points)) = trend {
            let color = if change.abs() < 0.1 {
                MUTED
            } else if change > 0.0 {
                rgba(121, 193, 116, 255)
            } else {
                rgba(227, 131, 109, 255)
            };
            let plot = cell(row, 0.49, 0.68);
            let point = |(x, y): (f64, f64)| {
                (
                    f64::from(plot.x) + x * f64::from(plot.width),
                    f64::from(plot.y) + (10.0 + 13.0 * y) * f64::from(s),
                )
            };
            for pair in points.windows(2) {
                p.draw_line(point(pair[0]), point(pair[1]), 1.5 * f64::from(s), MUTED);
            }
            let label = cell(row, 0.67, 0.91);
            self.label(
                p,
                Rect {
                    y: row.y + px(8, s),
                    height: px(17, s),
                    ..label
                },
                &format!("{change:+.0}%"),
                12.0 * s,
                color,
                false,
            );
            self.label(
                p,
                Rect {
                    y: row.y + px(25, s),
                    height: px(14, s),
                    ..cell(row, 0.49, 0.87)
                },
                "last 7 days",
                12.0 * s,
                MUTED,
                false,
            );
        }
        if let Some(league) = &estimate.source_league {
            self.label(
                p,
                Rect {
                    y: rect.y + px(44, s),
                    height: px(16, s),
                    ..rect
                },
                &format!("Prices from {league}"),
                11.0 * s,
                MUTED,
                false,
            );
        }
    }

    fn plaque_line(
        &self,
        p: &mut Canvas,
        rect: Rect,
        spans: &[(&str, f32, [u8; 4], bool)],
        gap: f32,
        s: f32,
    ) {
        let font = |bold| if bold { &self.ui_bold } else { &self.ui };
        let advance = |text: &str, size, bold| {
            if text == "\u{2248}" {
                // The reference's Lato lacks this glyph and uses its sans-serif fallback.
                size * s * (1124.0 / 2048.0)
            } else {
                text_width(font(bold), text, size * s)
            }
        };
        let width = spans
            .iter()
            .map(|(text, size, _, bold)| advance(text, *size, *bold))
            .sum::<f32>()
            + gap * s * spans.len().saturating_sub(1) as f32;
        let mut x = rect.x as f32 + (rect.width as f32 - width).max(0.0) / 2.0;
        for (text, size, color, bold) in spans {
            let width = advance(text, *size, *bold);
            if *text == "\u{2248}" {
                let height = (size * s).round() as u32;
                self.artwork.icon(
                    p,
                    Rect {
                        x: x.round() as u32,
                        y: rect.y + rect.height.saturating_sub(height) / 2,
                        width: width.ceil() as u32,
                        height,
                    },
                    "estimate-approximation",
                    false,
                );
            } else {
                p.draw_text_vertically_centered(
                    font(*bold),
                    TextLine::new(x.round() as u32, rect.y, rect.height),
                    size * s,
                    text,
                    *color,
                );
            }
            x += width + gap * s;
        }
    }
}
