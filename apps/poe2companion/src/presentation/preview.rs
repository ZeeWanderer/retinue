use super::evaluate::panel::direct::Direct;
use super::evaluate::{
    evaluate_model::{EvaluateModel, ItemAction},
    panel::{Frame, Interaction, Menu, PanelArtwork, Target},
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
    Market,
    MarketFolders,
    MarketEdit,
    MarketSearch,
    MarketResults,
    Session,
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
        PreviewState::Xp | PreviewState::Launcher | PreviewState::Settings
    ) {
        if matches!(state, PreviewState::Settings) {
            interaction.open_settings(&Default::default());
        } else {
            interaction.update_hud(
                matches!(state, PreviewState::Xp).then(super::progress::Line::preview),
                matches!(state, PreviewState::Launcher),
            );
        }
        let page = layout.resolve_at(
            view,
            frame,
            &EvaluateModel::default(),
            &interaction,
            None,
            None,
        )?;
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
            | PreviewState::MarketSearch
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
        PreviewState::MarketSearch | PreviewState::MarketResults
    ) {
        use crate::data::evaluation::{MarketCatalog, MarketItem};
        let id = model.begin_market(&Default::default())?;
        model.catalog_loaded(
            id,
            MarketCatalog {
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
        if matches!(state, PreviewState::MarketResults) {
            finder.select(0);
            finder.max_price = "100".into();
        }
    } else {
        model.evaluated(0, evaluation);
    }
    if let Some(profile) = data.get("profile") {
        model.apply_profile(serde_json::from_value(profile.clone()).map_err(|e| e.to_string())?);
    }
    model.visible = true;
    match state {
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
        PreviewState::Xp | PreviewState::Settings | PreviewState::Launcher => unreachable!(),
        PreviewState::Ready
        | PreviewState::Inspect
        | PreviewState::Session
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
        Some("league") => Some(Menu::League),
        Some("rarity") => Some(Menu::Rarity),
        Some("status") => Some(Menu::Status),
        Some("currency") => Some(Menu::Currency),
        Some("indexed") => Some(Menu::Indexed),
        _ => None,
    };
    if matches!(state, PreviewState::Session) {
        interaction.menu = Some(Menu::Session);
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
