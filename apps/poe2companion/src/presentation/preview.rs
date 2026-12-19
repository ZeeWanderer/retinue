use super::evaluate::panel::direct::Direct;
use super::evaluate::{
    evaluate_model::{EvaluateModel, GroupMode, ItemAction},
    panel::{Frame, Hud, Interaction, Menu, PanelArtwork, Target},
};
use crate::domain::{budget, currency};
use retinue_frame::sections::{SurfaceProducts, Target as RenderTarget};
use retinue_render::work::{Executor, Graph, Limits};
use std::num::NonZeroUsize;
use std::time::{Duration, Instant};

#[derive(Clone, Copy, Debug, clap::ValueEnum)]
pub enum PreviewState {
    Xp,
    Launcher,
    Settings,
    Profiles,
    Notes,
    NoteEdit,
    NoteWheel,
    NotePreview,
    Keyboard,
    WaystoneWarnings,
    ItemNotice,
    Shortcuts,
    StashWheel,
    CommandEdit,
    Market,
    MarketFolders,
    MarketEdit,
    MarketLinks,
    MarketImport,
    MarketSearch,
    MarketExchange,
    MarketCurrencies,
    MarketStats,
    MarketResults,
    Session,
    SessionAreas,
    SessionTrades,
    TipEvaluate,
    TipInspect,
    TipPrice,
    TipDps,
    TipMarket,
    SessionMini,
    SessionMiniAreas,
    SessionMiniTrades,
    SessionAfk,
    SessionClosing,
    TradeOffers,
    TradeAlert,
    MarketAlert,
    TradeStash,
    TradeDetails,
    TradeReplies,
    TradeWhisper,
    TradeWindow,
    TradeCompact,
    Inspect,
    Ready,
    Predicting,
    Estimate,
    EstimateError,
    Searching,
    Fetching,
    Results,
    ListingPreview,
    Empty,
    SearchError,
    FetchError,
    Cooldown,
}

pub fn preview(
    output: &std::path::Path,
    input: Option<&std::path::Path>,
    scale: f32,
    (width, height): (u32, u32),
    full_frame: bool,
    state: PreviewState,
    currency_assets: Option<&std::path::Path>,
) -> Result<(), String> {
    if !(640..=7680).contains(&width)
        || !(640..=4320).contains(&height)
        || !scale.is_finite()
        || !(0.5..=3.0).contains(&scale)
    {
        return Err("invalid preview dimensions or scale".into());
    }
    let mut view = PanelArtwork::new()?;
    let (sections, rect) = panel_preview(
        &mut view,
        input,
        scale,
        (width, height),
        state,
        currency_assets,
    )?;
    let budget = retinue_render::painter::render_thread_budget(4);
    let lanes = NonZeroUsize::new(budget.get() as usize).unwrap();
    let pixels = vec![0; width as usize * height as usize * 4];
    let mut graph = Graph::default();
    let pixels = match sections.enqueue_surface(
        &mut graph,
        pixels,
        (width, height),
        None,
        &SurfaceProducts::default(),
        lanes,
    ) {
        RenderTarget::Unchanged(pixels) => pixels,
        RenderTarget::Pending(mut sink) => {
            let pool = Executor::new(Limits {
                participants: lanes,
                tasks: 1,
            });
            pool.submit_frame(graph, || {})
                .map_err(|e| format!("preview submission: {e:?}"))?
                .wait()
                .map_err(|e| e.to_string())?;
            sink.take()
                .ok_or("preview destination was not completed")?
                .map_err(|e| format!("preview painting: {e:?}"))?
        }
    };
    let image = retinue_render::painter::straight_rgba(&pixels, width, height)?;
    if full_frame {
        image.save(output).map_err(|e| e.to_string())?;
        let metadata = serde_json::json!({
            "screen": {"width": width, "height": height}, "scale": scale,
            "state": format!("{state:?}"), "fixture": input,
            "bounds": {"x": rect.x, "y": rect.y, "width": rect.width, "height": rect.height},
        });
        std::fs::write(
            output.with_extension("json"),
            serde_json::to_vec_pretty(&metadata).unwrap(),
        )
        .map_err(|e| e.to_string())
    } else {
        retinue_render::image::imageops::crop_imm(&image, rect.x, rect.y, rect.width, rect.height)
            .to_image()
            .save(output)
            .map_err(|e| e.to_string())
    }
}

fn panel_preview(
    view: &mut PanelArtwork,
    input: Option<&std::path::Path>,
    scale: f32,
    (width, height): (u32, u32),
    state: PreviewState,
    currency_assets: Option<&std::path::Path>,
) -> Result<
    (
        std::sync::Arc<retinue_frame::sections::Sections>,
        retinue_ui::Rect,
    ),
    String,
> {
    let frame = Frame {
        size: (width, height),
        scale,
        zoom: scale,
        phase: 0.4,
    };
    let mut interaction = Interaction::default();
    let mut layout = Direct::default();
    if matches!(
        state,
        PreviewState::Xp
            | PreviewState::TipEvaluate
            | PreviewState::TipInspect
            | PreviewState::TipPrice
            | PreviewState::TipDps
            | PreviewState::TipMarket
            | PreviewState::SessionMini
            | PreviewState::SessionMiniAreas
            | PreviewState::SessionMiniTrades
            | PreviewState::SessionAfk
            | PreviewState::SessionClosing
            | PreviewState::TradeOffers
            | PreviewState::TradeAlert
            | PreviewState::MarketAlert
            | PreviewState::TradeStash
            | PreviewState::TradeDetails
            | PreviewState::TradeReplies
            | PreviewState::TradeWhisper
            | PreviewState::TradeWindow
            | PreviewState::TradeCompact
            | PreviewState::Launcher
            | PreviewState::Settings
            | PreviewState::Keyboard
            | PreviewState::WaystoneWarnings
            | PreviewState::ItemNotice
            | PreviewState::Profiles
            | PreviewState::Notes
            | PreviewState::NoteEdit
            | PreviewState::NoteWheel
            | PreviewState::NotePreview
            | PreviewState::Shortcuts
            | PreviewState::StashWheel
            | PreviewState::CommandEdit
    ) {
        let mut model = EvaluateModel::default();
        if matches!(state, PreviewState::MarketAlert) {
            model.live = super::live_search::Alerts::preview();
            interaction.hud.listings = true;
        } else if matches!(
            state,
            PreviewState::TradeOffers
                | PreviewState::TradeAlert
                | PreviewState::TradeStash
                | PreviewState::TradeDetails
                | PreviewState::TradeReplies
                | PreviewState::TradeWhisper
                | PreviewState::TradeWindow
                | PreviewState::TradeCompact
        ) {
            model.offers = super::offers::Inbox::preview();
            if matches!(
                state,
                PreviewState::TradeWhisper | PreviewState::TradeReplies
            ) {
                use super::offers::{Action, Command, replies};
                use crate::domain::offers::replies::Group;
                let inbox = &mut model.offers;
                let id = inbox.latest().unwrap().id;
                inbox
                    .replies
                    .set(Group::Incoming, 0, "Still interested in {itemname}?")?;
                inbox
                    .replies
                    .set(Group::Incoming, 1, "I can trade in five minutes, {trader}.")?;
                if matches!(state, PreviewState::TradeWhisper) {
                    interaction.hud.offers = true;
                    interaction.hover = Some(Target::Offer(Action::Copy(id, Command::Reply)));
                } else {
                    interaction.open_settings(&Default::default());
                    interaction.menu = Some(Menu::Offers);
                    let mut editor = replies::Editor::default();
                    editor.act(
                        replies::Action::Tab(Group::Incoming),
                        &mut inbox.replies,
                        |_| Ok(()),
                    )?;
                    editor.act(replies::Action::Edit(0), &mut inbox.replies, |_| Ok(()))?;
                    interaction.replies = Some(Box::new(editor));
                }
            } else if matches!(state, PreviewState::TradeWindow) {
                interaction.open_settings(&Default::default());
                interaction.menu = Some(Menu::Offers);
                interaction.offer_layout = true;
            } else if !matches!(state, PreviewState::TradeDetails) {
                if matches!(state, PreviewState::TradeCompact) {
                    let window = &mut model.offers.options.window;
                    window.compact = true;
                    window.bottom_up = true;
                    window.pinned = true;
                    window.height = 60;
                }
                model.offers.town = !matches!(state, PreviewState::TradeAlert);
                if matches!(state, PreviewState::TradeStash) {
                    model.offers.stash_open = true;
                    let id = model.offers.focused().unwrap().id;
                    model.offers.act(super::offers::Action::Locate(id));
                }
                interaction.hud.offers = true;
            } else {
                interaction.open_settings(&Default::default());
                interaction.menu = Some(Menu::Offers);
            }
        } else if matches!(
            state,
            PreviewState::Shortcuts | PreviewState::StashWheel | PreviewState::CommandEdit
        ) {
            use super::presets::{Action, Editor};
            use crate::domain::presets::{Entry, Kind, Presets};
            let book = Presets {
                stash: vec![
                    Entry {
                        name: "Waystones".into(),
                        text: "waystone".into(),
                        key: Some(7),
                    },
                    Entry {
                        name: "Rings and amulets".into(),
                        text: "ring|amulet".into(),
                        key: None,
                    },
                    Entry {
                        name: "Crafting".into(),
                        text: "essence".into(),
                        key: None,
                    },
                ],
                commands: vec![
                    Entry {
                        name: "Hideout".into(),
                        text: "/hideout".into(),
                        key: Some(5),
                    },
                    Entry {
                        name: "Time played".into(),
                        text: "/played".into(),
                        key: None,
                    },
                ],
                stash_wheel: true,
                command_wheel: false,
            };
            let kind = if matches!(state, PreviewState::CommandEdit) {
                Kind::Command
            } else {
                Kind::Stash
            };
            let mut editor = Editor::open(&Default::default(), &book, kind).unwrap();
            if kind == Kind::Command {
                editor.act(Action::Edit(0), |_| Ok(()))?;
            }
            if matches!(state, PreviewState::StashWheel) {
                interaction.open_wheel(editor.sectors(), Target::Preset, None);
                interaction.radial.as_mut().unwrap().selected = Some(1);
            }
            interaction.presets = Some(Box::new(editor));
        } else if matches!(
            state,
            PreviewState::Notes
                | PreviewState::NoteEdit
                | PreviewState::NoteWheel
                | PreviewState::NotePreview
        ) {
            use super::notes::{Action, Notes};
            use crate::domain::notes::{Book, Note};
            let book = Book {
                notes: [
                    ("Campaign route", "A2"),
                    ("Crafting", "C"),
                    ("Trading", "T"),
                    ("Waystones", "W"),
                    ("Boss checklist", "B"),
                ]
                .into_iter()
                .map(|(title, icon)| Note {
                    title: title.into(),
                    icon: icon.into(),
                    image: false,
                    lines: [
                        "# Before leaving town",
                        "",
                        "- Check resistances",
                        "- Replace flasks",
                        "",
                        "# Next stops",
                        "1. Return to the caravan",
                        "2. Check the waypoint",
                    ]
                    .map(String::from)
                    .to_vec(),
                })
                .collect(),
            };
            let mut notes = Notes::open(&Default::default(), Ok(book.into()), true).unwrap();
            if matches!(state, PreviewState::NoteWheel) {
                interaction.open_wheel(notes.sectors(), Target::Note, None);
                interaction.radial.as_mut().unwrap().selected = Some(0);
            } else if !matches!(state, PreviewState::Notes) {
                let (tx, _) = tokio::sync::mpsc::channel(1);
                notes.act(Action::Show(0), &tx)?;
                if matches!(state, PreviewState::NoteEdit) {
                    notes.act(Action::Edit, &tx)?;
                }
            }
            interaction.notes = Some(Box::new(notes));
        } else if matches!(state, PreviewState::ItemNotice) {
            interaction.item_notice(crate::domain::trade::ItemMiss::Empty);
        } else if matches!(state, PreviewState::Keyboard) {
            interaction.keymap = Some(Box::default());
        } else if matches!(state, PreviewState::WaystoneWarnings) {
            use super::evaluate::panel::warning_settings::Editor;
            use crate::domain::preferences::Preferences;
            interaction.open_settings(&Default::default());
            interaction.menu = Some(Menu::Waystones);
            interaction.warning_settings = Some(Box::new(Editor::new(
                &Preferences::default().waystone_warnings,
            )));
        } else if matches!(state, PreviewState::Settings | PreviewState::Profiles) {
            interaction.open_settings(&Default::default());
            if matches!(state, PreviewState::Profiles) {
                use super::evaluate::panel::profiles::{Action, Editor};
                let mut editor = Editor::new(Default::default());
                editor.act(Action::Add);
                *editor.name().unwrap() = "Armour".into();
                editor.act(Action::Section(0));
                editor.act(Action::Section(2));
                editor.act(Action::Bound {
                    upper: false,
                    delta: -15,
                });
                interaction.profiles = Some(Box::new(editor));
            }
        } else {
            use super::progress::{Mini, Recap};
            use crate::domain::preferences::tips::Tip;
            interaction.update_hud(Hud {
                tip: match state {
                    PreviewState::TipEvaluate => Some(Tip::Inventory),
                    PreviewState::TipInspect => Some(Tip::Waystone),
                    PreviewState::TipMarket => Some(Tip::Market),
                    PreviewState::TipPrice => Some(Tip::Price),
                    PreviewState::TipDps => Some(Tip::Dps),
                    _ => None,
                }
                .map(|kind| super::tutorial::Hint::new(kind, Default::default())),
                line: matches!(state, PreviewState::Xp).then(super::progress::Line::preview),
                mini: match state {
                    PreviewState::SessionMini | PreviewState::SessionClosing => {
                        Some(Mini::Summary(Recap::preview().session))
                    }
                    PreviewState::SessionMiniAreas => Recap::preview().activity.map(Mini::Areas),
                    PreviewState::SessionMiniTrades => {
                        let mut inbox = super::offers::Inbox::preview();
                        while let Some(id) = inbox.latest().map(|entry| entry.id) {
                            inbox.act(super::offers::Action::Finish(id));
                        }
                        inbox.finished.map(Mini::Trades)
                    }
                    _ => None,
                },
                afk_full: matches!(state, PreviewState::SessionAfk)
                    .then(super::progress::Recap::preview),
                closing: matches!(state, PreviewState::SessionClosing).then_some(2),
                gear: matches!(state, PreviewState::Launcher),
                ..Default::default()
            });
        }
        let page = layout.resolve_at(view, frame, &model, &interaction, None, None)?;
        return Ok((page.sections, view.bounds));
    }
    let source = if let Some(path) = input {
        std::fs::read(path).map_err(|e| e.to_string())?
    } else if matches!(
        state,
        PreviewState::Inspect
            | PreviewState::Market
            | PreviewState::MarketFolders
            | PreviewState::MarketEdit
            | PreviewState::MarketImport
            | PreviewState::MarketLinks
            | PreviewState::MarketSearch
            | PreviewState::MarketExchange
            | PreviewState::MarketCurrencies
            | PreviewState::MarketStats
            | PreviewState::MarketResults
    ) {
        include_bytes!("../../tests/fixtures/evaluate-reference.json").to_vec()
    } else {
        include_bytes!(concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/tests/fixtures/evaluate-preview.json"
        ))
        .to_vec()
    };
    let data: serde_json::Value = serde_json::from_slice(&source).map_err(|e| e.to_string())?;
    let evaluation: crate::data::evaluation::Evaluation =
        serde_json::from_value(data["evaluation"].clone()).map_err(|e| e.to_string())?;
    let mut model = EvaluateModel::new(evaluation.league.clone());
    if matches!(state, PreviewState::Inspect) {
        if let Some(warnings) = data.get("waystone_warnings") {
            model.waystone_warnings =
                serde_json::from_value(warnings.clone()).map_err(|e| e.to_string())?;
        }
        let generation = model.begin_copy(ItemAction::Inspect);
        model.copied(generation, String::new());
        model.inspected(
            generation,
            crate::data::evaluation::Inspection {
                item: evaluation.item,
                wiki_url: String::new(),
            },
        );
    } else if matches!(
        state,
        PreviewState::MarketExchange | PreviewState::MarketCurrencies
    ) {
        use super::evaluate::evaluate_model::Side;
        use crate::data::evaluation::{CatalogChoice, Choice, Listing, MarketCatalog, Results};
        let id = model.begin_exchange(&Default::default())?;
        let catalog = MarketCatalog {
            currencies: [
                ("alchemy", "Orb of Alchemy"),
                ("annul", "Orb of Annulment"),
                ("chaos", "Chaos Orb"),
                ("divine", "Divine Orb"),
                ("exalted", "Exalted Orb"),
                ("mirror", "Mirror of Kalandra"),
                ("regal", "Regal Orb"),
                ("vaal", "Vaal Orb"),
                ("chance", "Orb of Chance"),
            ]
            .map(|(id, text)| CatalogChoice {
                id: id.into(),
                text: text.into(),
            })
            .to_vec(),
            items: vec![],
            stats: vec![],
            leagues: evaluation.leagues,
            league: evaluation.league,
            search_options: [(
                "status".into(),
                [("online", "Online"), ("any", "Any")]
                    .map(|(id, text)| Choice {
                        id: Some(id.into()),
                        text: text.into(),
                    })
                    .to_vec(),
            )]
            .into(),
        };
        model.catalog_loaded(id, catalog);
        for name in ["divine", "chaos"] {
            let finder = model.finder.as_mut().unwrap();
            finder.pick_side(Some(Side::Want));
            finder.text = name.into();
            finder.edited();
            model.toggle_exchange_choice(0);
        }
        let choosing = matches!(state, PreviewState::MarketCurrencies);
        model
            .finder
            .as_mut()
            .unwrap()
            .pick_side(choosing.then_some(Side::Want));
        if !choosing {
            model.exchange_editor_mut().unwrap().min = "5".into();
            let listings = [
                ("Aster", "divine", 48., 1., 12),
                ("Aster", "chaos", 5., 2., 24),
                ("Dawn", "divine", 95., 2., 8),
                ("Ember", "chaos", 3., 1., 19),
            ]
            .map(|(seller, base, amount, lot, stock)| Listing {
                account: seller.into(),
                id: seller.into(),
                currency: "exalted".into(),
                base: base.into(),
                amount,
                lot: Some(lot),
                stock: Some(stock),
                online: true,
                ..Default::default()
            })
            .to_vec();
            model.searched(
                model.generation,
                Results {
                    total: 3,
                    returned: 4,
                    listings,
                    ..Default::default()
                },
            );
        }
    } else if matches!(
        state,
        PreviewState::MarketSearch
            | PreviewState::MarketStats
            | PreviewState::MarketResults
            | PreviewState::MarketImport
            | PreviewState::MarketLinks
    ) {
        use crate::data::evaluation::{MarketCatalog, MarketItem};
        let id = model.begin_market(&Default::default())?;
        model.catalog_loaded(
            id,
            MarketCatalog {
                currencies: vec![],
                stats: [
                    ("explicit.stat_3299347043", "# to maximum Life"),
                    ("implicit.stat_3299347043", "# to maximum Life"),
                    ("explicit.life_regen", "Regenerate # Life per second"),
                    ("pseudo.life", "# total maximum Life"),
                    ("explicit.fire_res", "#% to Fire Resistance"),
                    ("explicit.cold_res", "#% to Cold Resistance"),
                ]
                .into_iter()
                .map(|(id, text)| crate::data::evaluation::MarketStat {
                    id: id.into(),
                    text: text.into(),
                    numeric: true,
                    options: vec![],
                })
                .collect(),
                items: vec![
                    MarketItem {
                        base: "Gold Ring".into(),
                        name: None,
                    },
                    MarketItem {
                        base: "Gold Amulet".into(),
                        name: None,
                    },
                    MarketItem {
                        base: "Felt Cap".into(),
                        name: Some("Goldrim".into()),
                    },
                ],
                leagues: evaluation.leagues,
                league: evaluation.league,
                search_options: evaluation.search_options,
            },
        );
        let finder = model.finder.as_mut().unwrap();
        finder.text = "Gold".into();
        finder.edited();
        if matches!(
            state,
            PreviewState::MarketResults
                | PreviewState::MarketStats
                | PreviewState::MarketImport
                | PreviewState::MarketLinks
        ) {
            finder.select(0);
            finder.min_price = "1.5".into();
            finder.max_price = "100".into();
            if !matches!(
                state,
                PreviewState::MarketImport | PreviewState::MarketLinks
            ) {
                finder.open_stats();
                finder.stat_text = Some("Life".into());
                finder.edited();
            }
            if matches!(state, PreviewState::MarketResults) {
                finder.select(0);
                finder.groups.current_mut().filters[0].min = "50".into();
                finder.groups.add();
                finder.groups.current_mut().set_mode(GroupMode::Count);
                for _ in 0..2 {
                    finder.open_stats();
                    finder.stat_text = Some("resistance".into());
                    finder.edited();
                    finder.select(0);
                }
                for f in &mut finder.groups.current_mut().filters {
                    f.min = "25".into();
                }
                model.level.min = "60".into();
                model.rarity = Some("rare".into());
            }
        }
    } else {
        model.evaluated(0, evaluation);
    }
    if let Some(profile) = data.get("profile") {
        model.apply_profile(serde_json::from_value(profile.clone()).map_err(|e| e.to_string())?);
    }
    model.visible = true;
    match state {
        PreviewState::MarketImport | PreviewState::MarketLinks => {
            use super::evaluate::market::{Action, Market};
            let mut market = Market::empty(&Default::default(), Default::default()).unwrap();
            market.act(Action::Links, &model)?;
            if matches!(state, PreviewState::MarketImport) {
                let rows=serde_json::from_value(serde_json::json!([
                    {"name":"Levelling","color":"cyan"},{"name":"Rings","parent":0},
                    {"name":"Life","parent":1,"market":{"item":{"base":"Gold Ring"},"status":"securable",
                       "ungrouped":false,"groups":[]}}
                ])).map_err(|e|e.to_string())?;
                market.preview_import(model.catalog().ok_or("No catalog")?.clone(), rows)?;
            }
            interaction.market = Some(Box::new(market));
        }
        PreviewState::Market | PreviewState::MarketEdit | PreviewState::MarketFolders => {
            use super::evaluate::{
                evaluate_model::saved::SavedSearch,
                market::{Action, Market},
            };
            let mut market = Market::empty(&Default::default(), Default::default()).unwrap();
            model.text = "Item Class: Rings\nRarity: Rare\nGloom Finger\nGold Ring\n--------\nItem Level: 82".into();
            market.library.folders = vec!["Levelling".into(), "Endgame gear".into()];
            market.library.entries.push(SavedSearch::capture(&model)?);
            for filter in &mut model.filters {
                filter.enabled = true;
            }
            let mut entry = SavedSearch::capture(&model)?;
            entry.name = "Life and resistances".into();
            entry.folder = Some("Endgame gear".into());
            market.library.entries.push(entry);
            if matches!(state, PreviewState::MarketEdit) {
                market.act(Action::Edit(1), &model)?;
            } else if matches!(state, PreviewState::MarketFolders) {
                market.act(Action::Folders, &model)?;
            }
            interaction.market = Some(Box::new(market));
        }
        PreviewState::Xp
        | PreviewState::Notes
        | PreviewState::NoteEdit
        | PreviewState::NoteWheel
        | PreviewState::NotePreview
        | PreviewState::Shortcuts
        | PreviewState::StashWheel
        | PreviewState::CommandEdit
        | PreviewState::Settings
        | PreviewState::Keyboard
        | PreviewState::WaystoneWarnings
        | PreviewState::TradeOffers
        | PreviewState::TradeAlert
        | PreviewState::MarketAlert
        | PreviewState::TradeStash
        | PreviewState::TradeDetails
        | PreviewState::TradeReplies
        | PreviewState::TradeWhisper
        | PreviewState::TradeWindow
        | PreviewState::TradeCompact
        | PreviewState::ItemNotice
        | PreviewState::Profiles
        | PreviewState::Launcher => unreachable!(),
        PreviewState::Ready
        | PreviewState::Inspect
        | PreviewState::Session
        | PreviewState::TipEvaluate
        | PreviewState::TipInspect
        | PreviewState::TipPrice
        | PreviewState::TipDps
        | PreviewState::TipMarket
        | PreviewState::SessionMini
        | PreviewState::SessionMiniAreas
        | PreviewState::SessionMiniTrades
        | PreviewState::SessionAfk
        | PreviewState::SessionClosing
        | PreviewState::SessionAreas
        | PreviewState::SessionTrades
        | PreviewState::MarketExchange
        | PreviewState::MarketCurrencies
        | PreviewState::MarketStats
        | PreviewState::MarketSearch => {}
        PreviewState::Predicting => model.predicting = true,
        PreviewState::Estimate | PreviewState::EstimateError => {
            model.estimate = Some(
                serde_json::from_value(data.get("estimate").cloned().unwrap_or_else(|| {
                    serde_json::json!({"amount":40,"currency":"exalted",
                    "uncertainty":{"low":30,"high":50,"confidence":75}})
                }))
                .map_err(|e| e.to_string())?,
            );
            if matches!(state, PreviewState::EstimateError) {
                model.error = Some("Trade service unavailable".into());
            }
        }
        PreviewState::Searching => model.loading = true,
        PreviewState::Results
        | PreviewState::MarketResults
        | PreviewState::ListingPreview
        | PreviewState::Fetching
        | PreviewState::FetchError => {
            let results = data.get("results").ok_or("fixture has no results")?;
            model.results =
                Some(serde_json::from_value(results.clone()).map_err(|e| e.to_string())?);
            if matches!(state, PreviewState::MarketResults) {
                for row in &mut model.results.as_mut().unwrap().listings {
                    row.stat_ids = vec![
                        "explicit.stat_3299347043".into(),
                        "explicit.fire_res".into(),
                    ];
                }
                if let Some(rates) = data.get("rates")
                    && let Some(request) = model.comparison_request()
                {
                    model.compared(
                        request,
                        serde_json::from_value(rates.clone()).map_err(|e| e.to_string())?,
                    );
                    interaction.hover = Some(Target::ListingCurrency(0));
                    interaction.tooltip = true;
                }
            }
            if model.exchange_id().is_some() {
                model.estimate = data
                    .get("estimate")
                    .map(|value| serde_json::from_value(value.clone()))
                    .transpose()
                    .map_err(|e| e.to_string())?;
            }
            if matches!(state, PreviewState::Fetching | PreviewState::FetchError) {
                model.results.as_mut().unwrap().listings.clear();
                model.results.as_mut().unwrap().next_offset = Some(0);
                model.fetching = matches!(state, PreviewState::Fetching);
                if matches!(state, PreviewState::FetchError) {
                    model.fetch_error = Some("Trade service unavailable".into());
                }
            }
        }
        PreviewState::Empty => model.results = Some(Default::default()),
        PreviewState::SearchError => model.error = Some("Trade service unavailable".into()),
        PreviewState::Cooldown => {
            model.budget.observe(
                budget::Snapshot {
                    observed_at_ms: 1,
                    retry_after_ms: 10_000,
                    windows: vec![],
                },
                Instant::now() - Duration::from_millis(300),
            );
            model.retry_at = model.budget.retry_at();
        }
    }
    if let Some(path) = currency_assets {
        view.currencies = currency::preview(path, (20.0 * scale).round() as u32)?;
    }
    view.preview_time = Some(1791885600);
    if matches!(state, PreviewState::ListingPreview) {
        if model
            .results
            .as_ref()
            .is_none_or(|results| results.listings.len() < 2 || results.listings[1].item.is_none())
        {
            return Err("listing preview needs a second listing with item details".into());
        }
        interaction.hover = Some(Target::Listing(1));
        interaction.tooltip = true;
    }
    interaction.menu = match data["menu"].as_str() {
        Some("warning") if matches!(state, PreviewState::Inspect) => Some(Menu::Warning(0)),
        Some("settings") => Some(Menu::Settings),
        Some("trade-language") => Some(Menu::TradeLanguage),
        Some("league") => Some(Menu::League),
        Some("rarity") => Some(Menu::Rarity),
        Some("status") => Some(Menu::Status),
        Some("currency") => Some(Menu::Currency),
        Some("indexed") => Some(Menu::Indexed),
        _ => None,
    };
    if matches!(
        state,
        PreviewState::Session | PreviewState::SessionAreas | PreviewState::SessionTrades
    ) {
        interaction.menu = Some(Menu::Session);
        model.log = super::client_log::Feed::preview_area();
        use super::evaluate::panel::RecapPage;
        interaction.recap_page = match state {
            PreviewState::SessionAreas => RecapPage::Areas(0),
            PreviewState::SessionTrades => {
                model.offers = super::offers::Inbox::trades_preview();
                RecapPage::Trades(0)
            }
            _ => RecapPage::Summary,
        };
        interaction.recap = Some(super::progress::Recap::preview());
    }
    let mut page = layout.resolve_at(view, frame, &model, &interaction, None, None)?;
    if let Some(edit) = data.get("editor") {
        let index = edit["modifier"]
            .as_u64()
            .ok_or("editor.modifier must be an index")? as usize;
        let field = model
            .filters
            .get_mut(index)
            .ok_or("editor.modifier is out of range")?;
        field.enabled = true;
        let (target, value) = match edit["bound"].as_str() {
            Some("minimum") => (Target::Minimum(index), &field.min),
            Some("maximum") => (Target::Maximum(index), &field.max),
            _ => return Err("editor.bound must be minimum or maximum".into()),
        };
        interaction.focus = Some(target);
        view.begin_edit(target, value, edit["select_all"].as_bool().unwrap_or(false));
        page = layout.resolve_at(view, frame, &model, &interaction, None, Some(&page))?;
    }
    Ok((page.sections, view.bounds))
}
