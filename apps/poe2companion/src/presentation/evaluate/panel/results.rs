use super::*;
use crate::data::evaluation::Listing;

#[cfg(test)]
mod motion_comparison;

#[derive(Clone, Copy)]
pub(super) struct ListingBar {
    track: Rect,
    thumb: Rect,
    pub(super) max: usize,
}

impl ListingBar {
    fn new(list: Rect, visible: usize, total: usize, offset: usize, scale: f32) -> Option<Self> {
        let max = total.checked_sub(visible)?;
        if max == 0 || visible == 0 || list.height < 2 || list.width == 0 {
            return None;
        }
        let width = px(6, scale).clamp(1, list.width);
        let track = Rect {
            x: list.x + list.width - width,
            width,
            ..list
        };
        let height = ((track.height as f64 * visible as f64 / total as f64) as u32)
            .clamp(px(12, scale).clamp(1, track.height - 1), track.height - 1);
        let y = track.y
            + (f64::from(track.height - height) * offset.min(max) as f64 / max as f64).round()
                as u32;
        Some(Self {
            track,
            thumb: Rect { y, height, ..track },
            max,
        })
    }

    fn travel(self) -> f64 {
        (self.track.height - self.thumb.height).into()
    }

    fn grab(self, y: f64, offset: usize) -> f64 {
        if y >= f64::from(self.thumb.y) && y < f64::from(self.thumb.y + self.thumb.height) {
            y - f64::from(self.track.y)
                - self.travel() * offset.min(self.max) as f64 / self.max as f64
        } else {
            f64::from(self.thumb.height) * 0.5
        }
    }

    fn offset(self, y: f64, grab: f64) -> usize {
        (((y - f64::from(self.track.y) - grab) / self.travel()).clamp(0., 1.) * self.max as f64)
            .round() as usize
    }
}

impl PanelArtwork {
    pub(crate) fn listing_action(&self, target: Target) -> Option<&str> {
        self.listing_actions
            .iter()
            .find(|(key, _)| *key == target)
            .map(|(_, value)| value.as_str())
    }

    pub fn grab_listings(&self, interaction: &mut Interaction, y: f64) {
        interaction.wheel = None;
        interaction.listing_grab = self.listing_bar.map(|bar| bar.grab(y, interaction.scroll));
        self.scrub_listings(interaction, y);
    }

    pub fn scrub_listings(&self, interaction: &mut Interaction, y: f64) -> bool {
        let Some(bar) = self.listing_bar else {
            interaction.listing_grab = None;
            return false;
        };
        let Some(grab) = interaction.listing_grab else {
            return false;
        };
        let next = bar.offset(y, grab);
        std::mem::replace(&mut interaction.scroll, next) != next
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Column {
    CopyPrice,
    AddStats,
    Pay,
    Receive,
    Stock,
    Price,
    TradeMethod,
    ItemLevel,
    RequiredLevel,
    GemLevel,
    Quality,
    Sockets,
    Dps,
    Account,
    Listed,
}

impl Column {
    fn sort(self) -> Option<ListingSort> {
        Some(match self {
            Self::Price | Self::Pay => ListingSort::Price,
            Self::Stock => ListingSort::Stock,
            Self::ItemLevel => ListingSort::ItemLevel,
            Self::RequiredLevel => ListingSort::RequiredLevel,
            Self::GemLevel => ListingSort::GemLevel,
            Self::Sockets => ListingSort::Sockets,
            Self::Dps => ListingSort::Dps,
            Self::Quality => ListingSort::Quality,
            Self::Listed => ListingSort::Listed,
            _ => return None,
        })
    }
    fn title(self) -> &'static str {
        match self {
            Self::CopyPrice | Self::AddStats | Self::TradeMethod => "",
            Self::Pay => "Pay",
            Self::Receive => "Receive",
            Self::Price => "Price",
            Self::Stock => "Stock",
            Self::ItemLevel => "iLvL",
            Self::RequiredLevel => "rLvL",
            Self::GemLevel => "LvL",
            Self::Quality => "Q%",
            Self::Sockets => "S+",
            Self::Dps => "DPS",
            Self::Account => "Account",
            Self::Listed => "Listed",
        }
    }

    fn width(self) -> u32 {
        match self {
            Self::CopyPrice | Self::AddStats => 24,
            Self::Price => 90,
            Self::Pay | Self::Receive => 94,
            Self::Stock => 72,
            Self::TradeMethod => 12,
            Self::ItemLevel | Self::RequiredLevel => 50,
            Self::GemLevel | Self::Sockets => 44,
            Self::Quality | Self::Dps => 52,
            Self::Listed => 72,
            Self::Account => 0,
        }
    }

    fn value(self, listing: &Listing, now: u64) -> String {
        let integer = |value: Option<u32>| value.map(|n| n.to_string()).unwrap_or_default();
        match self {
            Self::CopyPrice | Self::AddStats | Self::TradeMethod | Self::Pay | Self::Receive => {
                String::new()
            }
            Self::Price => format!(
                "{} \u{00d7} {}",
                number(listing.amount),
                listing.currency.replace('_', " ")
            ),
            Self::ItemLevel => integer(listing.item_level),
            Self::Stock => integer(listing.stock),
            Self::RequiredLevel => integer(listing.required_level),
            Self::GemLevel => integer(listing.gem_level),
            Self::Quality => format!("{}%", listing.quality),
            Self::Sockets => integer(listing.gem_sockets),
            Self::Dps => listing.dps.map(number).unwrap_or_else(|| "-".into()),
            Self::Account => listing.account.clone(),
            Self::Listed => age(listing.indexed_at, now),
        }
    }
}

fn columns(
    rarity: &str,
    category: &str,
    mixed: bool,
    add_stats: bool,
    rect: Rect,
    scale: f32,
) -> Vec<(Column, Rect)> {
    let exchange = category == "exchange";
    let mut columns = if category == "market_exchange" {
        vec![Column::Pay, Column::Receive]
    } else if exchange {
        vec![Column::CopyPrice, Column::Price]
    } else if add_stats {
        vec![Column::AddStats, Column::Price]
    } else {
        vec![Column::Price]
    };
    if mixed {
        columns.push(Column::TradeMethod);
    }
    columns.extend(match (rarity, category) {
        (_, "exchange" | "market_exchange") => vec![Column::Stock],
        ("Unique", c) if c.starts_with("weapon.") => vec![Column::RequiredLevel, Column::Dps],
        (_, c) if c.starts_with("weapon.") => vec![Column::ItemLevel, Column::Dps],
        ("Gem", _) => vec![Column::GemLevel, Column::Sockets, Column::Quality],
        ("Unique", _) => vec![Column::RequiredLevel, Column::Quality],
        _ => vec![Column::ItemLevel, Column::Quality],
    });
    columns.extend([Column::Account, Column::Listed]);
    let width = |c: Column| {
        if exchange && c == Column::Price {
            124
        } else {
            c.width()
        }
    };
    let fixed: u32 = columns.iter().map(|c| width(*c)).sum();
    let available = rect.width as f32 / scale;
    let mut offset = 0.0;
    columns
        .into_iter()
        .map(|column| {
            let start = (offset * scale).round() as u32;
            offset += if column == Column::Account {
                (available - fixed as f32).max(0.0)
            } else {
                width(column) as f32
            };
            (
                column,
                Rect {
                    x: rect.x + start,
                    width: (offset * scale).round() as u32 - start,
                    ..rect
                },
            )
        })
        .collect()
}

fn trade_method_icon(p: &mut Canvas, cell: Rect, instant: bool, color: [u8; 4], scale: f32) {
    let s = f64::from(scale);
    let x = f64::from(cell.x);
    let y = f64::from(cell.y) + (f64::from(cell.height) - 12.0 * s) / 2.0;
    let mut stroke = |points: &[(f64, f64)]| {
        for pair in points.windows(2) {
            let [(ax, ay), (bx, by)] = [pair[0], pair[1]];
            p.draw_line(
                (x + ax * s, y + ay * s),
                (x + bx * s, y + by * s),
                1.4 * s,
                color,
            );
        }
    };
    if instant {
        stroke(&[
            (2., 3.5),
            (2., 1.5),
            (10.5, 1.5),
            (10.5, 10.5),
            (2., 10.5),
            (2., 8.5),
        ]);
        stroke(&[(0.5, 6.), (7., 6.)]);
        stroke(&[(5., 3.8), (7.5, 6.), (5., 8.2)]);
    } else {
        stroke(&[
            (1., 1.5),
            (11., 1.5),
            (11., 8.),
            (6., 8.),
            (3., 10.8),
            (3., 8.),
            (1., 8.),
            (1., 1.5),
        ]);
        for dx in [3., 5.5, 8.] {
            stroke(&[(dx, 4.75), (dx + 0.9, 4.75)]);
        }
    }
}

impl PanelArtwork {
    pub(super) fn price_hint(&self, model: &EvaluateModel, row: &Listing) -> String {
        if let Some(editor) = model.exchange_editor() {
            return editor.name(&row.currency).to_owned();
        }
        let name = |id: &str| {
            self.currencies
                .get(id)
                .map_or_else(|| id.to_owned(), |icon| icon.source.text.clone())
        };
        match model.equivalent(row) {
            Some((currency, amount)) if amount < 0.01 => format!("<0.01 {}", name(currency)),
            Some((currency, amount)) => format!("\u{2248} {} {}", number(amount), name(currency)),
            None => name(&row.currency),
        }
    }

    pub(super) fn paint_results(
        &mut self,
        p: &mut Canvas,
        layout: &Layout,
        model: &EvaluateModel,
        interaction: &Interaction,
        s: f32,
    ) {
        let Some(results) = &model.results else {
            return;
        };
        let table = layout.bounds(Node::Table);
        fill(p, table, rgba(49, 48, 42, 255));
        let (rarity, category) = model
            .evaluation
            .as_ref()
            .map(|e| {
                (
                    e.item.rarity.as_str(),
                    if e.item.exchange_id.is_some() {
                        "exchange"
                    } else {
                        e.item.category.as_deref().unwrap_or_default()
                    },
                )
            })
            .unwrap_or_default();
        let editor = model.exchange_editor();
        let category = if editor.is_some() {
            "market_exchange"
        } else {
            category
        };
        let mixed = results.listings.iter().any(|l| l.trade_type == "secure")
            && results.listings.iter().any(|l| l.trade_type == "whisper");
        let add_stats =
            model.finder.is_some() && results.listings.iter().any(|l| !l.stat_ids.is_empty());
        let columns = columns(rarity, category, mixed, add_stats, table, s);
        for (column, rect) in &columns {
            let text_x = self.table_text(
                p,
                *rect,
                column.title(),
                true,
                *column == Column::Account,
                rgba(203, 201, 191, 255),
                s,
            );
            if let Some(sort) = column.sort()
                && !(category == "exchange" && sort == ListingSort::Listed)
                && editor
                    .is_none_or(|exchange| exchange.single_pair() && sort != ListingSort::Listed)
            {
                self.hits.push(Hit {
                    target: Target::Sort(sort),
                    rect: *rect,
                });
                if sort != model.sort {
                    continue;
                }
                let x = text_x.saturating_sub(px(10, s)) as f64;
                let y = (rect.y + rect.height / 2) as f64;
                let direction = if model.descending { 1.0 } else { -1.0 };
                p.draw_line(
                    (x, y - 5.0 * s as f64),
                    (x, y + 5.0 * s as f64),
                    s as f64,
                    MUTED,
                );
                for dx in [-4.0, 4.0] {
                    p.draw_line(
                        (x + dx * s as f64, y),
                        (x, y + direction * 5.0 * s as f64),
                        s as f64,
                        MUTED,
                    );
                }
            }
        }
        let list = layout.bounds(Node::Listings);
        self.visible_listings = visible_rows(list, s);
        self.hits.push(Hit {
            target: Target::Results,
            rect: list,
        });
        if results.listings.is_empty() && results.next_offset.is_none() && !model.results_stale {
            self.label(
                p,
                Rect {
                    y: list.y + px(4, s),
                    height: px(19, s),
                    ..list
                },
                "No results",
                12.0 * s,
                MUTED,
                false,
            );
        }
        let now = self.preview_time.unwrap_or(self.time);
        let scroll = interaction
            .scroll
            .min(results.listings.len().saturating_sub(self.visible_listings));
        for (index, listing) in results
            .listings
            .iter()
            .enumerate()
            .skip(scroll)
            .take(self.visible_listings)
        {
            if let Some(indexed) = listing.indexed_at {
                let seconds = now.saturating_sub(indexed);
                let unit = if seconds >= 86400 {
                    86400
                } else if seconds >= 3600 {
                    3600
                } else if seconds >= 60 {
                    60
                } else {
                    1
                };
                let next = indexed.saturating_add((seconds / unit + 1).saturating_mul(unit));
                self.age_deadline = Some(self.age_deadline.map_or(next, |at| at.min(next)));
            }
            let slot = index - scroll;
            let y = list.y + px(slot as u32 * 32, s);
            let row = Rect {
                y,
                height: list.y + px((slot + 1) as u32 * 32, s) - y,
                ..list
            };
            if listing.item.is_some() {
                self.hits.push(Hit {
                    target: Target::Listing(slot),
                    rect: row,
                });
            }
            fill(p, row, PANEL);
            fill(
                p,
                Rect {
                    y: row.y + row.height - u(s),
                    height: u(s),
                    ..row
                },
                rgba(35, 34, 29, 255),
            );
            let opacity = match listing
                .indexed_at
                .map(|at| now.saturating_sub(at) / 86400)
                .unwrap_or(0)
            {
                0 => 255,
                1..7 => 242,
                7..30 => 230,
                _ => 204,
            };
            for (column, cell) in &columns {
                let rect = Rect {
                    y: row.y,
                    height: row.height,
                    ..*cell
                };
                if matches!(column, Column::CopyPrice | Column::AddStats) {
                    let button = Rect {
                        x: rect.x + px(1, s),
                        y: row.y + px(5, s),
                        width: px(22, s),
                        height: px(22, s),
                    };
                    if *column == Column::AddStats {
                        if !listing.stat_ids.is_empty() && !model.loading && !model.results_stale {
                            self.listing_actions
                                .push((Target::ListingStats(index), listing.id.clone()));
                            self.icon_button(
                                p,
                                button,
                                Target::ListingStats(index),
                                Icon::Plus,
                                interaction,
                                s,
                            );
                        }
                        continue;
                    }
                    let target = Target::CopyPrice(index);
                    if let Some(note) = model.price_note(index) {
                        self.listing_actions.push((target, note));
                    }
                    self.hits.push(Hit {
                        target,
                        rect: button,
                    });
                    let hovered = interaction.hover == Some(target);
                    surface(
                        p,
                        button,
                        px(4, s),
                        BORDER,
                        if hovered {
                            rgba(49, 48, 42, 255)
                        } else {
                            PANEL
                        },
                        u(s),
                    );
                    for (dx, dy) in [(6, 4), (9, 7)] {
                        let sheet = Rect {
                            x: button.x + px(dx, s),
                            y: button.y + px(dy, s),
                            width: px(9, s),
                            height: px(11, s),
                        };
                        fill(p, sheet, PANEL);
                        frame(p, sheet, if hovered { INK } else { MUTED }, u(s));
                    }
                    continue;
                }
                let mut color = if *column == Column::Price { INK } else { MUTED };
                color[3] = opacity;
                if *column == Column::TradeMethod {
                    if listing.trade_type == "secure" || listing.trade_type == "whisper" {
                        self.hits.push(Hit {
                            target: Target::TradeMethod(slot),
                            rect,
                        });
                        trade_method_icon(p, rect, listing.trade_type == "secure", color, s);
                    }
                    continue;
                }
                if matches!(column, Column::Pay | Column::Receive) {
                    let (amount, currency, target) = match column {
                        Column::Pay => (
                            listing.amount,
                            &listing.currency,
                            Target::ListingCurrency(slot),
                        ),
                        _ => (
                            listing.lot.unwrap_or(1.),
                            &listing.base,
                            Target::ListingWant(slot),
                        ),
                    };
                    self.hits.push(Hit { target, rect });
                    if self.price_icon(currency, s) {
                        self.listing_price(p, rect, amount, currency, INK, s);
                    } else {
                        let short = crate::domain::currency::abbreviation(currency);
                        let name = if short == currency {
                            editor.map_or(short, |e| e.name(currency))
                        } else {
                            short
                        };
                        self.table_text(
                            p,
                            rect,
                            &format!("{} {name}", number(amount)),
                            true,
                            false,
                            INK,
                            s,
                        );
                    }
                    continue;
                }
                if *column == Column::Price {
                    self.hits.push(Hit {
                        target: Target::ListingCurrency(slot),
                        rect,
                    });
                    if let Some(lot) = listing.lot {
                        let price = listing.amount / lot;
                        let ratio = if price < 1. {
                            format!("{:.1} {} 1", 1. / price, "\u{2194}")
                        } else {
                            format!("{price:.1}")
                        };
                        self.exchange_price(p, rect, &ratio, &listing.currency, color, s, false);
                        continue;
                    }
                    if self.price_icon(&listing.currency, s) {
                        self.listing_price(p, rect, listing.amount, &listing.currency, color, s);
                        continue;
                    }
                }
                self.table_text(
                    p,
                    rect,
                    &column.value(listing, now),
                    *column == Column::Price,
                    *column == Column::Account,
                    color,
                    s,
                );
            }
        }
        if let Some(bar) = ListingBar::new(
            list,
            self.visible_listings,
            results.listings.len(),
            scroll,
            s,
        ) {
            fill(p, bar.track, BORDER);
            fill(p, bar.thumb, MUTED);
            self.hits.push(Hit {
                target: Target::ResultsScrollbar,
                rect: bar.track,
            });
            self.listing_bar = Some(bar);
        }
    }

    fn table_text(
        &self,
        p: &mut Canvas,
        rect: Rect,
        value: &str,
        emphasized: bool,
        leading: bool,
        color: [u8; 4],
        s: f32,
    ) -> u32 {
        let font = if emphasized {
            &self.ui_semibold
        } else {
            &self.ui
        };
        let padding = px(12, s);
        let text = elide(
            font,
            value,
            12.0 * s,
            rect.width.saturating_sub(padding * 2),
        );
        let width = text_width(font, &text, 12.0 * s).ceil() as u32;
        let x = if leading {
            rect.x + padding
        } else {
            rect.x + rect.width.saturating_sub(padding + width)
        };
        p.draw_text_vertically_centered(
            font,
            TextLine::new(x, rect.y, rect.height),
            12.0 * s,
            &text,
            color,
        );
        x
    }

    pub(super) fn paint_item_header(
        &mut self,
        p: &mut Canvas,
        rect: Rect,
        item: &Item,
        name: &str,
        s: f32,
    ) {
        let double = !name.is_empty() && name != item.base;
        self.artwork.header(p, rect, &item.rarity, double);
        let title = if name.is_empty() { &item.base } else { name };
        let line = Rect {
            x: rect.x + px(if double { 45 } else { 30 }, s),
            y: rect.y + px(5, s),
            width: rect
                .width
                .saturating_sub(px(if double { 90 } else { 60 }, s)),
            height: px(if double { 22 } else { 24 }, s),
        };
        self.item_label(p, line, title, 19.0 * s, rarity_color(&item.rarity));
        if double {
            self.item_label(
                p,
                Rect {
                    y: rect.y + px(27, s),
                    ..line
                },
                &item.base,
                19.0 * s,
                rarity_color(&item.rarity),
            );
        }
    }

    pub(super) fn prepare_artwork(
        &mut self,
        layout: &Layout,
        model: &EvaluateModel,
        preview: Option<&ListingPreview<'_>>,
        s: f32,
    ) -> Result<(), String> {
        self.artwork.begin_frame();
        self.artwork
            .prepare_controls((px(24, s), px(20, s)), (px(16, s), px(16, s)))?;
        let item = model.item();
        if let Some(header) = layout.find_bounds(Node::Header) {
            self.artwork.prepare_header(
                header,
                item.map_or("Normal", |item| &item.rarity),
                item.is_some_and(|item| !item.name.is_empty() && item.name != item.base),
            )?;
        }
        if let Some(preview) = preview {
            let item = preview.item;
            let (width, height) = listing_header_size(item, preview.scale);
            self.artwork.prepare_header(
                Rect {
                    x: 0,
                    y: 0,
                    width,
                    height,
                },
                &item.rarity,
                !listing_name(item).is_empty(),
            )?;
        }
        Ok(())
    }

    pub(super) fn paint_item_row(
        &self,
        p: &mut Canvas,
        rect: Rect,
        row: &Row,
        rarity: &str,
        selected: bool,
        s: f32,
    ) {
        let color = if row
            .lines
            .first()
            .is_some_and(|line| matches!(line.as_str(), "Corrupted" | "Twice Corrupted"))
        {
            rgba(210, 0, 0, 255)
        } else if row.modifier.is_some() || matches!(row.query, Some(Target::Condition(_))) {
            BLUE
        } else {
            ITEM_LABEL
        };
        if let Some((tier, ink)) = &row.style.tier {
            p.draw_text_vertically_centered(
                &self.item,
                TextLine::new(rect.x + px(6, s), rect.y, rect.height),
                ITEM_TEXT_SIZE * s,
                tier,
                *ink,
            );
        }
        self.paint_row_text(p, rect, row, rarity, selected, color, s);
    }

    pub(super) fn paint_row_text(
        &self,
        p: &mut Canvas,
        rect: Rect,
        row: &Row,
        rarity: &str,
        selected: bool,
        color: [u8; 4],
        s: f32,
    ) {
        let start = rect.y
            + ((rect.height as f32 - row.lines.len() as f32 * 20.0 * s) / 2.0).max(0.0) as u32;
        for (n, line) in row.lines.iter().enumerate() {
            let y = start + px(n as u32 * 20, s);
            // Fontin's centered raster baseline lands one device pixel below the browser's.
            let text_y = y.saturating_sub(1);
            if selected {
                let width = (text_width(&self.item, line, ITEM_TEXT_SIZE * s).ceil() as u32
                    + px(8, s))
                .min(rect.width);
                fill(
                    p,
                    Rect {
                        x: rect.x + (rect.width - width) / 2,
                        y: y + u(s),
                        width,
                        height: px(17, s),
                    },
                    rgba(255, 255, 255, 41),
                );
            }
            if row.style.has_values() {
                self.paint_value_line(
                    p,
                    row,
                    n,
                    Rect {
                        y: text_y,
                        height: px(20, s),
                        ..rect
                    },
                    s,
                );
            } else if let Some((label, value)) = line.split_once(": ")
                && matches!(row.query, Some(Target::Level | Target::Menu(Menu::Rarity)))
            {
                let prefix = format!("{label}: ");
                let x = rect.x
                    + rect.width.saturating_sub(
                        text_width(&self.item, line, ITEM_TEXT_SIZE * s).ceil() as u32,
                    ) / 2;
                p.draw_text_vertically_centered(
                    &self.item,
                    TextLine::new(x, text_y, px(20, s)),
                    ITEM_TEXT_SIZE * s,
                    &prefix,
                    ITEM_LABEL,
                );
                p.draw_text_vertically_centered(
                    &self.item,
                    TextLine::new(
                        x + text_width(&self.item, &prefix, ITEM_TEXT_SIZE * s).round() as u32,
                        text_y,
                        px(20, s),
                    ),
                    ITEM_TEXT_SIZE * s,
                    value,
                    if row.query == Some(Target::Menu(Menu::Rarity)) {
                        rarity_color(rarity)
                    } else {
                        ITEM_VALUE
                    },
                );
            } else {
                self.item_label(
                    p,
                    Rect {
                        x: rect.x + px(16, s),
                        y: text_y,
                        width: rect.width - px(32, s),
                        height: px(20, s),
                    },
                    line,
                    ITEM_TEXT_SIZE * s,
                    color,
                );
            }
        }
    }

    pub(super) fn paint_listing_preview(
        &mut self,
        p: &mut Canvas,
        layout: &Layout,
        model: &EvaluateModel,
        preview: ListingPreview<'_>,
    ) {
        let ListingPreview {
            slot,
            item,
            x,
            scale: s,
        } = preview;
        let size = layout.1;
        let rows = self.rows_for_item(item, s);
        let width = px(CONTENT as u32 + 18, s);
        let (_, header_height) = listing_header_size(item, s);
        let inset = px(9, s);
        let padding = px(6, s);
        let row_height = |row: &Row| (row.height() * s).round() as u32;
        let height =
            (header_height + 2 * (inset + padding) + rows.iter().map(row_height).sum::<u32>())
                .min(size.1);
        let content = layout.bounds(Node::Content);
        let rect = Rect {
            x,
            y: (content.y + px(4, s)).min(size.1.saturating_sub(height)),
            width,
            height,
        };
        surface(p, rect, px(4, s), BORDER, rgba(35, 34, 29, 255), u(s));
        let body = rect.inset(inset);
        fill(p, body, PANEL);
        self.paint_item_header(
            p,
            Rect {
                height: header_height,
                ..body
            },
            item,
            listing_name(item),
            s,
        );
        let mut y = body.y + header_height + padding;
        for row in &rows {
            let h = row_height(row);
            if y + h + padding > body.y + body.height {
                break;
            }
            let mut bounds = Rect {
                x: body.x,
                y,
                width: body.width,
                height: h,
            };
            if row.separator {
                self.artwork.divider(
                    p,
                    Rect {
                        y: bounds.y + u(s),
                        height: px(8, s),
                        ..bounds
                    },
                    &item.rarity,
                    s,
                );
                bounds.y += px(ITEM_SEPARATOR, s);
                bounds.height -= px(ITEM_SEPARATOR, s);
            }
            let selected =
                match row.query {
                    Some(Target::Menu(Menu::Rarity)) => model.rarity.is_some(),
                    Some(Target::Level) => model.level.enabled,
                    Some(Target::Condition(index)) => {
                        model.evaluation.as_ref().is_some_and(|evaluation| {
                            let condition = &item.conditions[index];
                            condition.id.is_some()
                                && evaluation.item.conditions.iter().enumerate().any(
                                    |(i, other)| {
                                        condition.id == other.id
                                            && condition.text == other.text
                                            && model.conditions.get(i).copied().unwrap_or(false)
                                    },
                                )
                        })
                    }
                    _ => false,
                };
            self.paint_item_row(p, bounds, row, &item.rarity, selected, s);
            y += h;
        }
        self.hits.push(Hit {
            target: Target::Listing(slot),
            rect,
        });
        let left = self.bounds.x.min(rect.x);
        let top = self.bounds.y.min(rect.y);
        self.bounds = Rect {
            x: left,
            y: top,
            width: (self.bounds.x + self.bounds.width).max(rect.x + rect.width) - left,
            height: (self.bounds.y + self.bounds.height).max(rect.y + rect.height) - top,
        };
    }

    pub(super) fn paint_error(&self, p: &mut Canvas, rect: Rect, message: &str, s: f32) {
        plaques::plaque(p, rect, plaques::Plaque::Error, s);
        let diameter = px(16, s);
        let icon = Rect {
            x: rect.x + px(13, s),
            y: rect.y + (rect.height - diameter) / 2,
            width: diameter,
            height: diameter,
        };
        self.artwork.icon(p, icon, "search-error", false);
        for (index, line) in wrap(
            &self.ui,
            message,
            14.0 * s,
            rect.width.saturating_sub(px(52, s)),
        )
        .iter()
        .enumerate()
        {
            p.draw_text_vertically_centered(
                &self.ui,
                TextLine::new(
                    rect.x + px(39, s),
                    rect.y + px(18, s) + px(index as u32 * 17, s),
                    px(17, s),
                ),
                14.0 * s,
                line,
                rgba(203, 201, 191, 255),
            );
        }
    }
}

fn visible_rows(list: Rect, s: f32) -> usize {
    let count = (list.height as f32 / (32. * s)).round() as u32;
    // Round the row boundary once, just as when placing the hit rectangles.
    (if px(count * 32, s) > list.height {
        count.saturating_sub(1)
    } else {
        count
    }) as usize
}

// A hover follows the screen slot, not an absolute result index. Wheel input
// need not generate a pointer-motion event when the row changes underneath it.
pub(super) fn visible_listing<'a>(
    model: &'a EvaluateModel,
    input: &Interaction,
    layout: &Layout,
    s: f32,
    slot: usize,
) -> Option<&'a Listing> {
    let rows = &model.results.as_ref()?.listings;
    let count = visible_rows(layout.find_bounds(Node::Listings)?, s);
    if slot >= count {
        return None;
    }
    let offset = input.scroll.min(rows.len().saturating_sub(count));
    rows.get(offset + slot)
}

fn preview_slot(input: &Interaction) -> Option<usize> {
    if input.menu.is_some()
        || input.listing_grab.is_some()
        || input.drag.is_some()
        || input.selecting
    {
        return None;
    }
    match input.hover? {
        Target::Listing(slot) | Target::ListingCurrency(slot) | Target::TradeMethod(slot) => {
            Some(slot)
        }
        _ => None,
    }
}

pub(super) struct ListingPreview<'a> {
    slot: usize,
    item: &'a Item,
    x: u32,
    scale: f32,
}

impl<'a> ListingPreview<'a> {
    pub(super) fn resolve(
        model: &'a EvaluateModel,
        input: &Interaction,
        layout: &Layout,
        s: f32,
    ) -> Option<Self> {
        let slot = preview_slot(input)?;
        let item = visible_listing(model, input, layout, s, slot)?
            .item
            .as_ref()?;
        let anchor = layout.bounds(Node::Content);
        let right = anchor.x + anchor.width;
        let room = layout.1.0.saturating_sub(right);
        let width = CONTENT as u32 + 18;
        // Preserve the authored scale on either side before fitting a narrow window.
        let scale = s.min(room.max(anchor.x) as f32 / width as f32);
        let x = if px(width, scale) <= room {
            right
        } else {
            anchor.x - px(width, scale)
        };
        Some(Self {
            slot,
            item,
            x,
            scale,
        })
    }
}

fn listing_name(item: &Item) -> &str {
    if item.rarity == "Unique" && item.name != item.base {
        &item.name
    } else {
        ""
    }
}

fn listing_header_size(item: &Item, scale: f32) -> (u32, u32) {
    (
        px(CONTENT as u32 + 18, scale).saturating_sub(2 * px(9, scale)),
        px(
            if !listing_name(item).is_empty() {
                54
            } else {
                34
            },
            scale,
        ),
    )
}

#[cfg(test)]
mod tests {
    use super::super::fixture::PanelFixture;
    use super::*;
    use crate::data::evaluation::Results;

    #[test]
    fn frame_lab_evaluate_listing_scroll_trace() {
        use retinue_render::frame_lab::{
            Solid, Target as LabTarget,
            scroll::{ScrollProgram, Track},
        };
        let mut model = fixture();
        let rows = &mut model.results.as_mut().unwrap().listings;
        *rows = rows.iter().cloned().cycle().take(180).collect();
        let total = rows.len() as u32;
        let mut panel = PanelFixture::new().unwrap();
        let mut program = ScrollProgram::default();
        let mut runs = [0; 2];
        for scale in [1.0, 1.2] {
            let frame = Frame {
                size: (1300, 1600),
                scale,
                zoom: scale,
                phase: 0.,
            };
            let mut interaction = Interaction::default();
            panel.present(frame, &model, &interaction).unwrap();
            // Incoming slot from the host: the list viewport, not the stock thumb/track layout.
            let list = panel
                .hits
                .iter()
                .find(|h| h.target == Target::Results)
                .unwrap()
                .rect;
            let width = px(6, scale);
            let origin = (list.x + list.width - width, list.y);
            let rail = Rect {
                width,
                height: list.height,
                ..Default::default()
            };
            let visible = list.height / px(32, scale);
            assert!(visible > 0 && visible < total);
            let mut targets = [
                LabTarget::new(width, rail.height),
                LabTarget::new(width, rail.height),
            ];
            let mut reference = vec![0; (frame.size.0 * frame.size.1 * 4) as usize];
            for (i, offset) in [0, 1, 1, 47, total - visible, 0].into_iter().enumerate() {
                interaction.scroll = offset as usize;
                panel
                    .paint_region(
                        &mut reference,
                        frame,
                        &model,
                        &interaction,
                        Damage::Full.regions(frame.size),
                    )
                    .unwrap();
                let (scene, work) = program.resolve(
                    Track {
                        rail,
                        hit: rail,
                        visible_units: visible,
                        total_units: total,
                        minimum: px(12, scale),
                        round_length: false,
                        minimum_travel: 1,
                    },
                    offset,
                    Solid {
                        rect: rail,
                        bgra: BORDER,
                        ..Default::default()
                    },
                    Solid {
                        bgra: MUTED,
                        ..Default::default()
                    },
                );
                for (n, ran) in runs.iter_mut().zip(work) {
                    *n += u32::from(ran);
                }
                let target = &mut targets[i % 2];
                target.issue(scene).unwrap().submitted();
                target.check_crop(&reference, frame.size.0, origin);
                for x in [-0.5, 0.5, f64::from(width) - 0.5, f64::from(width) + 0.5] {
                    let y = f64::from(rail.height) * 0.5;
                    assert_eq!(
                        scene.hit.contains(x, y),
                        panel.hit(f64::from(origin.0) + x, f64::from(origin.1) + y)
                            == Some(Target::ResultsScrollbar)
                    );
                }
            }
        }
        assert_eq!(runs, [2, 10]);
        println!(
            "Evaluate: 12 frames, {runs:?} measure/place calls, {} program bytes",
            size_of_val(&program)
        );
    }

    #[test]
    fn exchange_stock_keeps_its_fields_without_equipment_controls() {
        let data: serde_json::Value = serde_json::from_str(include_str!(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/tests/fixtures/evaluate-exchange.json"
        )))
        .unwrap();
        let mut model = EvaluateModel::new("Standard".into());
        model.evaluated(
            0,
            serde_json::from_value(data["evaluation"].clone()).unwrap(),
        );
        let mut view = PanelFixture::new().unwrap();
        for s in [1.0, 1.25] {
            let rows = view.rows(&model, s);
            let layout = view.layout((1280, 960), (0, 0), s, &rows, 0, false, &model);
            assert_eq!(rows[0].lines, ["Stock: 5"]);
            assert!(layout.find_bounds(Node::Profiles).is_none());
            assert!(layout.bounds(Node::Item).height.abs_diff(px(33, s)) <= 1);
            let frame = Frame {
                size: (1280, 960),
                scale: s,
                zoom: s,
                phase: 0.,
            };
            model.results = Some(serde_json::from_value(data["results"].clone()).unwrap());
            model.estimate = Some(serde_json::from_value(data["estimate"].clone()).unwrap());
            view.present(frame, &model, &Interaction::default())
                .unwrap();
            for target in [
                Target::Minimum(0),
                Target::Maximum(0),
                Target::Menu(Menu::Currency),
                Target::CopyPrice(0),
                Target::Sort(ListingSort::Stock),
            ] {
                assert!(
                    view.hits.iter().any(|hit| hit.target == target),
                    "{target:?}"
                );
            }
            assert!(!view.hits.iter().any(|hit| matches!(
                hit.target,
                Target::Modifier(_)
                    | Target::Menu(Menu::Indexed | Menu::Status)
                    | Target::Sort(ListingSort::Listed)
            )));
            model.estimate = None;
            view.present(frame, &model, &Interaction::default())
                .unwrap();
            assert!(
                view.hits
                    .iter()
                    .any(|hit| hit.target == Target::CopyPrice(1))
            );
            assert!(
                !view
                    .hits
                    .iter()
                    .any(|hit| hit.target == Target::EstimateAmount)
            );
        }
    }

    #[test]
    fn scrollbar_hit_drag_release_and_wheel_share_the_listing_offset() {
        let mut model = fixture();
        let rows = &mut model.results.as_mut().unwrap().listings;
        *rows = rows.iter().cloned().cycle().take(1000).collect();
        let mut interaction = Interaction {
            scroll: 511,
            ..Default::default()
        };
        let mut view = PanelFixture::new().unwrap();
        let frame = Frame {
            size: (1280, 960),
            scale: 1.2,
            zoom: 1.2,
            phase: 0.,
        };
        view.present(frame, &model, &interaction).unwrap();
        let bar = view.listing_bar.unwrap();
        let x = f64::from(bar.thumb.x + bar.thumb.width / 2);
        let y = f64::from(bar.thumb.y + 2);
        assert_eq!(view.hit(x, y), Some(Target::ResultsScrollbar));
        view.grab_listings(&mut interaction, y);
        assert_eq!(interaction.scroll, 511, "no rounding jump on grab");
        assert!(view.scrub_listings(&mut interaction, 0.));
        assert_eq!(interaction.scroll, 0);
        assert!(view.scrub_listings(&mut interaction, 2000.));
        assert_eq!(interaction.scroll, bar.max);
        interaction.listing_grab = None;
        assert!(!view.scrub_listings(&mut interaction, y));
        let listing = view.hit(x - 50., y).unwrap();
        for i in 1..=4 {
            assert_eq!(
                view.scroll_rows(&mut interaction, &model, listing, -0.25),
                i == 4
            );
        }
        assert_eq!(interaction.scroll, bar.max - 1);
        assert!(view.scroll_rows(&mut interaction, &model, Target::ResultsScrollbar, 1.));
        assert_eq!(interaction.scroll, bar.max);
        let middle = f64::from(bar.track.y) + 0.25 * f64::from(bar.track.height);
        view.grab_listings(&mut interaction, middle);
        assert!(interaction.scroll > 0 && interaction.scroll < bar.max / 2);
        interaction.leave_panel();
        assert!(!view.scrub_listings(&mut interaction, y));
        assert!(ListingBar::new(bar.track, 10, 10, 0, 1.).is_none());
    }

    #[test]
    fn translated_results_keep_local_ink_at_the_surface_edge() {
        let mut model = fixture();
        let mut rows = model.results.take();
        let listings = &mut rows.as_mut().unwrap().listings;
        *listings = listings.iter().cloned().cycle().take(40).collect();
        let mut evaluation = model.evaluation.as_deref().unwrap().clone();
        let mods = evaluation.item.modifiers.clone();
        evaluation
            .item
            .modifiers
            .extend(mods.into_iter().cycle().take(24));
        model.evaluated(model.generation, evaluation);
        let mut view = PanelFixture::new().unwrap();
        let frame = Frame {
            size: (840, 640),
            scale: 1.,
            zoom: 1.,
            phase: 0.,
        };
        let start = std::time::Instant::now();
        let mut tick = |model: &EvaluateModel, ms| {
            view.present_at(
                frame,
                model,
                &Interaction::default(),
                Some(start + std::time::Duration::from_millis(ms)),
            )
            .unwrap();
            view.scene().clone()
        };
        let results_key = Key::new("evaluate.results", 0);
        tick(&model, 0);
        model.results = rows;
        let first = tick(&model, 1000);
        let (_, initial) = first.sources().find(|(k, _)| *k == results_key).unwrap();
        let bounds = initial.product.bounds();
        assert!(
            i64::from(initial.origin.1) + i64::from(bounds.y) + i64::from(bounds.height) > 640,
            "origin {:?} extent {:?} coverage {:?}",
            initial.origin,
            bounds,
            initial.coverage
        );
        for ms in [1033, 1067, 1100, 1150] {
            let next = tick(&model, ms);
            let (_, current) = next.sources().find(|(k, _)| *k == results_key).unwrap();
            assert!(current.origin.1 < initial.origin.1);
            assert!(std::ptr::eq(current.product, initial.product));
        }
    }

    #[test]
    fn selected_text_includes_reference_side_shadows_without_expanding_the_row() {
        let view = PanelFixture::new().unwrap();
        let row = Row {
            style: Default::default(),
            lines: vec!["Modifiable".into()],
            modifier: None,
            separator: false,
            query: Some(Target::Condition(0)),
        };
        for scale in [1.0, 1.2, 1.25, 1.5] {
            let rect = Rect {
                x: 0,
                y: 0,
                width: px(400, scale),
                height: px(20, scale),
            };
            let draw = |selected| {
                let mut recording = Recording::new((rect.width, rect.height));
                view.paint_item_row(&mut recording, rect, &row, "Rare", selected, scale);
                let scene = retinue_frame::sections::Sections::resolve(
                    recording.finish(),
                    None,
                    &mut Default::default(),
                );
                super::motion_comparison::render(&scene, (rect.width, rect.height), rect)
            };
            let plain = draw(false);
            let selected = draw(true);
            let changed: Vec<_> = selected
                .chunks_exact(4)
                .zip(plain.chunks_exact(4))
                .enumerate()
                .filter(|(_, (a, b))| a != b)
                .map(|(i, _)| (i as u32 % rect.width, i as u32 / rect.width))
                .collect();
            let left = changed.iter().map(|p| p.0).min().unwrap();
            let right = changed.iter().map(|p| p.0).max().unwrap();
            let top = changed.iter().map(|p| p.1).min().unwrap();
            let bottom = changed.iter().map(|p| p.1).max().unwrap();
            assert_eq!(
                right - left + 1,
                text_width(&view.item, "Modifiable", ITEM_TEXT_SIZE * scale).ceil() as u32
                    + px(8, scale)
            );
            assert_eq!(top, u(scale));
            assert_eq!(bottom - top + 1, px(17, scale));
        }
    }

    #[test]
    fn item_groups_and_profiles_match_reference_vertical_spacing() {
        let mut view = PanelFixture::new().unwrap();
        let mut model = fixture();
        model.results = None;
        for scale in [1.0, 1.2, 1.25, 1.5] {
            let rows = view.rows(&model, scale);
            let layout = view.layout((2560, 1440), (0, 0), scale, &rows, 0, true, &model);
            let search = layout.bounds(Node::Search);
            let profiles = layout.bounds(Node::Profiles);
            assert!((search.y as i32 - px(289, scale) as i32).abs() <= 1);
            assert!((profiles.y as i32 - px(240, scale) as i32).abs() <= 1);
        }
    }

    pub(super) fn fixture() -> EvaluateModel {
        let data: serde_json::Value = serde_json::from_str(include_str!(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/tests/fixtures/evaluate-reference.json"
        )))
        .unwrap();
        let mut model = EvaluateModel::new("Forbidden Rites".into());
        model.evaluated(
            0,
            serde_json::from_value(data["evaluation"].clone()).unwrap(),
        );
        model.results = Some(serde_json::from_value::<Results>(data["results"].clone()).unwrap());
        model
    }

    #[test]
    fn columns_share_fixed_boundaries_at_fractional_scale() {
        for s in [1.0, 1.2, 1.25, 1.5] {
            let table = Rect {
                x: 73,
                y: 30,
                width: px(400, s),
                height: px(32, s),
            };
            for rarity in ["Rare", "Unique", "Gem"] {
                let columns = columns(rarity, "accessory.ring", false, false, table, s);
                assert_eq!(columns[0].0, Column::Price);
                assert_eq!(columns[0].1.x, table.x);
                assert_eq!(columns[0].1.width, px(90, s));
                for pair in columns.windows(2) {
                    assert_eq!(pair[0].1.x + pair[0].1.width, pair[1].1.x);
                }
                let last = columns.last().unwrap().1;
                assert_eq!(last.x + last.width, table.x + table.width);
                assert_eq!(
                    columns.iter().any(|(c, _)| *c == Column::Sockets),
                    rarity == "Gem"
                );
                assert_eq!(
                    columns.iter().any(|(c, _)| *c == Column::RequiredLevel),
                    rarity == "Unique"
                );
            }
            for (rarity, level) in [
                ("Unique", Column::RequiredLevel),
                ("Rare", Column::ItemLevel),
            ] {
                let weapon = columns(rarity, "weapon.spear", false, false, table, s);
                assert_eq!((weapon[1].0, weapon[2].0), (level, Column::Dps));
            }
            let exchange = columns("Currency", "exchange", false, false, table, s);
            assert_eq!(exchange[0].0, Column::CopyPrice);
            assert_eq!(exchange[1].1.x, table.x + px(24, s));
        }
    }

    #[test]
    fn reveal_clips_ink_and_input_together_then_stops_waking() {
        use std::time::{Duration, Instant};
        let render = Frame {
            size: (1280, 900),
            zoom: 1.0,
            scale: 1.0,
            phase: 0.0,
        };
        let mut reading = EvaluateModel::new("Standard".into());
        reading.loading = true;
        let full = fixture();
        let interaction = Interaction::default();
        let mut view = PanelFixture::new().unwrap();
        view.preview_time = Some(100);
        let start = Instant::now();
        let prepare = |view: &mut PanelFixture, model: &EvaluateModel, ms| {
            view.present_at(
                render,
                model,
                &interaction,
                Some(start + Duration::from_millis(ms)),
            )
            .unwrap()
        };
        prepare(&mut view, &reading, 0);
        let before = view.panel.height;
        assert!(view.deadline().is_none());
        prepare(&mut view, &full, 5);
        assert_eq!(view.panel.height, before);
        prepare(&mut view, &full, 65);
        let middle = view.panel.height;
        assert!(before < middle && view.deadline().is_some());
        let edge = view.panel.y + middle;
        assert!(
            view.pointer_regions()
                .iter()
                .all(|r| r.y + r.height <= edge)
        );
        let surface = Rect {
            width: render.size.0,
            height: render.size.1,
            ..Default::default()
        };
        let mut pixels = vec![0; (surface.width * surface.height * 4) as usize];
        view.paint_presented(&mut pixels, surface).unwrap();
        assert!(
            pixels[(edge * surface.width * 4) as usize..]
                .iter()
                .all(|&v| v == 0)
        );
        let damage = prepare(&mut view, &full, 200);
        assert!(view.panel.height > middle && view.deadline().is_none());
        assert!(view.pointer_regions().iter().any(|r| r.y + r.height > edge));
        view.paint_presented(&mut pixels, damage.regions(render.size))
            .unwrap();
        let mut settled = vec![0; pixels.len()];
        let mut reference = PanelFixture::new().unwrap();
        reference.preview_time = view.preview_time;
        reference
            .paint(&mut settled, render, &full, &interaction)
            .unwrap();
        assert!(
            pixels == settled,
            "the last animated frame must match the settled panel"
        );
    }

    #[test]
    fn modifier_collapse_retains_paint_not_hits_and_reverses_from_current_height() {
        for (size, scale) in [((1280, 1100), 1.0), ((1280, 900), 1.25)] {
            check_modifier_disclosure(Frame {
                size,
                scale,
                zoom: scale,
                phase: 0.0,
            });
        }
    }

    fn check_modifier_disclosure(frame: Frame) {
        use std::time::{Duration, Instant};
        let mut model = fixture();
        let mut view = PanelFixture::new().unwrap();
        let start = Instant::now();
        let interaction = Interaction::default();
        let sample = |v: &mut PanelFixture, m: &EvaluateModel, ms| {
            v.present_at(
                frame,
                m,
                &interaction,
                Some(start + Duration::from_millis(ms)),
            )
            .unwrap();
            v.panel.height
        };
        let expanded = sample(&mut view, &model, 0);
        let heading = view.field_rect(Target::Sort(ListingSort::Price)).unwrap();
        let surface = Rect {
            width: frame.size.0,
            height: frame.size.1,
            ..Default::default()
        };
        let mut before = vec![0; (surface.width * surface.height * 4) as usize];
        view.paint_presented(&mut before, surface).unwrap();
        let mut after = vec![0; before.len()];
        let results = model.results.take();
        model.filters[0].enabled = !model.filters[0].enabled;
        model.invalidate();
        assert_eq!(sample(&mut view, &model, 10), expanded);
        assert!(
            view.hits.iter().all(|h| h.target != Target::Search),
            "incoming Search has no visible area on the first exit frame"
        );
        assert!(view.field_rect(Target::Sort(ListingSort::Price)).is_none());
        assert!(view.deadline().is_some());
        view.paint_presented(&mut after, surface).unwrap();
        let row = ((heading.y + heading.height / 2) * surface.width + heading.x) as usize * 4;
        let range = row..row + heading.width as usize * 4;
        assert!(before[range.clone()].chunks_exact(4).any(|p| p[0] > 100));
        assert_eq!(before[range.clone()], after[range]);
        let halfway = sample(&mut view, &model, 70);
        assert!(halfway < expanded);
        let scene = view.scene().clone();
        let layers = scene.sources().collect::<Vec<_>>();
        let index = |k| {
            layers
                .iter()
                .position(|(key, _)| *key == Key::new(k, 0))
                .unwrap()
        };
        let incoming = layers[index("evaluate.search-button")].1.coverage;
        let outgoing = layers[index("evaluate.results")].1.coverage;
        assert!(
            !incoming.intersection(outgoing).is_empty(),
            "replacement must share the layout slot"
        );
        let alpha = |name| layers[index(name)].1.opacity;
        let search_alpha = alpha("evaluate.search-button");
        let results_alpha = alpha("evaluate.results");
        assert!(search_alpha > 0 && results_alpha < 255);
        assert!((i32::from(search_alpha) + i32::from(results_alpha) - 255).abs() <= 1);
        let button_ink = super::motion_comparison::render(
            &scene.select_local([index("evaluate.search-button")]),
            frame.size,
            surface,
        );
        view.paint_presented(&mut after, surface).unwrap();
        let mut hits = view.hits.iter().filter(|h| h.target == Target::Search);
        let button = hits.next().unwrap().rect;
        let caps: Vec<_> = hits.collect();
        assert_eq!(caps.len(), 2);
        for cap in caps {
            let rect = cap.rect;
            assert!(rect.width > 0 && rect.height > 0);
            assert!(
                (rect.x..rect.x + rect.width)
                    .filter(|&x| x < button.x || x >= button.x + button.width)
                    .any(|x| (rect.y..rect.y + rect.height).any(|y| {
                        let i = ((y * surface.width + x) * 4) as usize;
                        button_ink[i + 3] >= search_alpha.div_ceil(4)
                    })),
                "missing visible ornament during collapse: {rect:?}"
            );
        }
        model.results = results;
        assert_eq!(sample(&mut view, &model, 70), halfway);
        view.paint_presented(&mut before, surface).unwrap();
        let overlap = incoming.intersection(outgoing);
        for y in overlap.y..overlap.y + overlap.height {
            let first = ((y * surface.width + overlap.x) * 4) as usize;
            let row = first..first + overlap.width as usize * 4;
            assert!(
                before[row.clone()] == after[row],
                "ink jumped at reversal on row {y}"
            );
        }
        assert!(
            sample(&mut view, &model, 90) <= halfway,
            "spring preserves velocity at reversal"
        );
        assert_eq!(sample(&mut view, &model, 950), expanded);
        assert!(view.deadline().is_none());

        model.invalidate();
        sample(&mut view, &model, 1000);
        let collapsed = sample(&mut view, &model, 1900);
        assert!(collapsed < halfway);
        assert!(view.deadline().is_none());
        assert!(
            !view
                .scene()
                .sources()
                .any(|(key, _)| key == Key::new("evaluate.results", 0))
        );
        view.paint_presented(&mut after, surface).unwrap();
        let mut reference = PanelFixture::new().unwrap();
        reference
            .paint(&mut before, frame, &model, &interaction)
            .unwrap();
        assert!(
            before == after,
            "settled collapse must match an unanimated frame"
        );
    }

    #[test]
    fn trade_method_only_occupies_space_on_mixed_pages() {
        let render = Frame {
            size: (1280, 900),
            scale: 1.0,
            zoom: 1.0,
            phase: 0.0,
        };
        let mut model = fixture();
        let mut view = PanelFixture::new().unwrap();
        for (method, count) in [("secure", 0), ("whisper", 3), ("secure", 0)] {
            model.results.as_mut().unwrap().listings[0].trade_type = method.into();
            view.present(render, &model, &Interaction::default())
                .unwrap();
            assert_eq!(
                view.hits
                    .iter()
                    .filter(|h| matches!(h.target, Target::TradeMethod(_)))
                    .count(),
                count
            );
        }
    }

    #[test]
    fn fetch_states_preserve_table_geometry_and_cooldown_disables_refresh() {
        let mut model = fixture();
        let mut view = PanelFixture::new().unwrap();
        for scale in [1.0, 1.25] {
            let rows = view.rows(&model, scale);
            let base = view.layout((1920, 1080), (100, 32), scale, &rows, 0, true, &model);
            for state in ["refreshing", "fetching", "failed", "cooldown", "ready"] {
                model.loading = state == "refreshing";
                model.fetching = state == "fetching";
                model.fetch_error =
                    matches!(state, "failed" | "cooldown").then(|| "rate limited".into());
                model.retry_at = (state == "cooldown")
                    .then(|| std::time::Instant::now() + std::time::Duration::from_secs(30));
                let layout = view.layout((1920, 1080), (100, 32), scale, &rows, 0, true, &model);
                for node in [
                    Node::Status,
                    Node::ResultFilters,
                    Node::Table,
                    Node::Listings,
                ] {
                    assert_eq!(layout.bounds(node), base.bounds(node));
                }
                assert!(layout.find_bounds(Node::Error).is_none());
                let mut pixels = vec![0; 1920 * 1080 * 4];
                view.paint(
                    &mut pixels,
                    Frame {
                        size: (1920, 1080),
                        scale,
                        zoom: scale,
                        phase: 0.0,
                    },
                    &model,
                    &Interaction::default(),
                )
                .unwrap();
                assert_eq!(
                    view.hits.iter().any(|h| h.target == Target::Search),
                    matches!(state, "failed" | "ready")
                );
                assert_eq!(
                    view.hits.iter().any(|h| h.target == Target::TradeLink),
                    state == "ready"
                );
            }
        }
    }

    #[test]
    fn listing_hover_tracks_the_visible_slot_without_a_hint_delay() {
        let mut model = fixture();
        let rows = &mut model.results.as_mut().unwrap().listings;
        *rows = rows.iter().cloned().cycle().take(50).collect();
        let mut view = PanelFixture::new().unwrap();
        for s in [1., 1.2, 1.25] {
            let frame = Frame {
                size: (1920, 1080),
                scale: s,
                zoom: s,
                phase: 0.,
            };
            let mut input = Interaction::default();
            view.present(frame, &model, &input).unwrap();
            let list = view
                .hits
                .iter()
                .find(|h| h.target == Target::Results)
                .unwrap()
                .rect;
            let at = |x, y| (f64::from(list.x + px(x, s)), f64::from(list.y + px(y, s)));
            let popup = |view: &PanelFixture| {
                view.hits
                    .iter()
                    .find(|h| matches!(h.target, Target::Listing(_)) && h.rect.width == px(418, s))
                    .map(|h| (h.target, h.rect))
            };
            for (x, target) in [
                (12, Target::ListingCurrency(0)),
                (50, Target::ListingCurrency(0)),
                (269, Target::Listing(0)),
            ] {
                let (x, y) = at(x, 16);
                input.hover = view.move_pointer(x, y);
                assert_eq!(input.hover, Some(target));
                assert!(!input.tooltip);
                view.present(frame, &model, &input).unwrap();
                assert_eq!(popup(&view).unwrap().0, Target::Listing(0));
            }
            assert!(!input.waiting_for_hint());
            let initial = popup(&view).unwrap().1;
            assert!(view.scroll_rows(&mut input, &model, Target::Listing(0), 1.));
            view.present(frame, &model, &input).unwrap();
            let second = popup(&view).unwrap().1;
            assert_ne!(
                initial.height, second.height,
                "stationary pointer follows wheel"
            );
            let (x, y) = at(269, 48);
            input.hover = view.move_pointer(x, y);
            assert_eq!(input.hover, Some(Target::Listing(1)));
            input.position = Some((1900, 0));
            view.present(frame, &model, &input).unwrap();
            let (target, left) = popup(&view).unwrap();
            assert_eq!(target, Target::Listing(1));
            assert_eq!(left.x + left.width, view.panel.x);
            input.listing_grab = Some(0.);
            view.present(frame, &model, &input).unwrap();
            assert_eq!(popup(&view), None);
            input.leave_panel();
            view.present(frame, &model, &input).unwrap();
            assert_eq!(popup(&view), None);
        }
    }

    #[test]
    fn narrow_window_fits_preview_on_roomier_side_without_covering_the_list() {
        let model = fixture();
        let mut view = PanelFixture::new().unwrap();
        for (x, right) in [(140, true), (238, false)] {
            let frame = Frame {
                size: (800, 720),
                scale: 1.,
                zoom: 1.,
                phase: 0.,
            };
            let input = Interaction {
                position: Some((x, 0)),
                hover: Some(Target::Listing(0)),
                ..Default::default()
            };
            view.present(frame, &model, &input).unwrap();
            let preview = view
                .hits
                .iter()
                .rev()
                .find(|h| h.target == Target::Listing(0))
                .unwrap()
                .rect;
            assert!(preview.height > 32);
            assert!(preview.width < 418);
            if right {
                assert_eq!(preview.x, view.panel.x + view.panel.width);
                assert_eq!(preview.x + preview.width, frame.size.0);
            } else {
                assert_eq!(preview.x, 0);
                assert_eq!(preview.width, view.panel.x);
            }
        }
    }

    #[test]
    fn listing_preview_uses_fetched_item_and_has_no_editable_controls() {
        let model = fixture();
        let mut view = PanelFixture::new().unwrap();
        for s in [1.0, 1.2, 1.25] {
            let size = (1920, 1080);
            let mut pixels = vec![0; size.0 as usize * size.1 as usize * 4];
            let interaction = Interaction {
                hover: Some(Target::Listing(1)),
                ..Interaction::default()
            };
            view.paint(
                &mut pixels,
                Frame {
                    size,
                    scale: s,
                    zoom: s,
                    phase: 0.0,
                },
                &model,
                &interaction,
            )
            .unwrap();
            let popup = view
                .hits
                .iter()
                .find(|hit| hit.target == Target::Listing(1) && hit.rect.width == px(418, s))
                .unwrap()
                .rect;
            assert_eq!(popup.x, view.panel.x + view.panel.width);
            // The selected Modifiable label is the last row. Summing logical
            // heights then rounding used to skip it at fractional scale.
            let center = popup.x + popup.width / 2;
            let baseline = popup.y + popup.height - px(25, s);
            assert!(
                (baseline - 5..=baseline + 5).any(|y| (center - 35..center + 35).any(|x| {
                    let offset = ((size.0 * y + x) * 4) as usize;
                    pixels[offset] > 170 && pixels[offset + 2] < pixels[offset]
                })),
                "last affix group missing at {s}"
            );
            assert!(popup.x + popup.width <= size.0 && popup.y + popup.height <= size.1);
            assert_eq!(
                view.hit((popup.x + 20) as f64, (popup.y + 20) as f64),
                Some(Target::Listing(1))
            );
            assert!(
                view.hits
                    .iter()
                    .filter(|hit| popup.contains(hit.rect.x as f64, hit.rect.y as f64))
                    .all(|hit| view.hit(hit.rect.x as f64, hit.rect.y as f64)
                        == Some(Target::Listing(1)))
            );
            assert!(
                view.rows_for_item(
                    model.results.as_ref().unwrap().listings[1]
                        .item
                        .as_ref()
                        .unwrap(),
                    s
                )
                .iter()
                .any(|row| row.lines.iter().any(|line| line == "+90 to maximum Life"))
            );
            let item = model.results.as_ref().unwrap().listings[1]
                .item
                .as_ref()
                .unwrap();
            assert!(
                view.rows_for_item(item, s)
                    .iter()
                    .find(|row| row.lines.iter().any(|line| line == "Quality: +20%"))
                    .unwrap()
                    .separator
            );
            assert_eq!(
                model.filters.iter().filter(|filter| filter.enabled).count(),
                0
            );
            assert_eq!(view.bounds.x + view.bounds.width, popup.x + popup.width);
        }
    }

    #[test]
    fn error_plaque_precedes_search_and_wraps_without_clipping() {
        let mut model = fixture();
        model.results = None;
        let mut view = PanelFixture::new().unwrap();
        for message in [
            "Trade service unavailable",
            "The trade service returned an error. Please wait for its rate limit to expire before trying this search again.",
        ] {
            model.error = Some(message.into());
            for s in [1.0, 1.25] {
                let rows = view.rows(&model, s);
                let layout = view.layout((1920, 1080), (100, 32), s, &rows, 0, true, &model);
                let error = layout.bounds(Node::Error);
                let search = layout.bounds(Node::Search);
                let lines = wrap(&view.ui, message, 14.0 * s, px(348, s)).len();
                assert_eq!(error.width, px(400, s));
                assert!((error.height as f32 - (36 + lines as u32 * 17) as f32 * s).abs() <= 1.0);
                assert!(search.y >= error.y + error.height + px(8, s) - 1);
                assert!(layout.find_bounds(Node::Footer).is_none());
            }
        }
    }
}
