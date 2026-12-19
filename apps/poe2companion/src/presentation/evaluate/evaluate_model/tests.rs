use super::*;
use crate::domain::trade::validate_item_text;
use serde_json::{Value, json};

fn market_catalog() -> MarketCatalog {
    let evaluation = fixture().evaluation.unwrap();
    MarketCatalog {
        currencies: vec![],
        stats: vec![],
        items: vec![
            MarketItem {
                base: "Gold Ring".into(),
                name: None,
            },
            MarketItem {
                base: "Felt Cap".into(),
                name: Some("Goldrim".into()),
            },
        ],
        leagues: evaluation.leagues.clone(),
        league: evaluation.league.clone(),
        search_options: evaluation.search_options.clone(),
    }
}

fn exchange_catalog() -> MarketCatalog {
    let mut catalog = market_catalog();
    catalog.items.clear();
    catalog.currencies = [
        ("exalted", "Exalted Orb"),
        ("divine", "Divine Orb"),
        ("chaos", "Chaos Orb"),
        ("annul", "Orb of Annulment"),
    ]
    .map(|(id, text)| CatalogChoice {
        id: id.into(),
        text: text.into(),
    })
    .to_vec();
    catalog.search_options.insert(
        "status".into(),
        ["online", "any"]
            .map(|id| Choice {
                id: Some(id.into()),
                text: id.into(),
            })
            .to_vec(),
    );
    catalog
}

fn toggle_currency(model: &mut EvaluateModel, side: Side, needle: &str) {
    let finder = model.finder.as_mut().unwrap();
    finder.pick_side(Some(side));
    finder.text = needle.into();
    finder.edited();
    assert_eq!(finder.currency_suggestions().count(), 1);
    model.toggle_exchange_choice(0);
    model.finder.as_mut().unwrap().pick_side(None);
}

#[test]
fn exchange_checks_both_sides_and_rebinds_favorites_by_id_and_label() {
    let gate = Default::default();
    let mut model = EvaluateModel::default();
    let id = model.begin_exchange(&gate).unwrap();
    let mut catalog = exchange_catalog();
    assert!(model.catalog_loaded(id, catalog.clone()));
    assert!(model.query().is_err());
    let finder = model.finder.as_mut().unwrap();
    finder.pick_side(Some(Side::Want));
    assert!(
        !finder
            .currency_suggestions()
            .any(|(_, c)| c.id == "exalted")
    );
    toggle_currency(&mut model, Side::Want, "orb DIV");
    assert_eq!(model.query().unwrap()["collapse"], false);
    toggle_currency(&mut model, Side::Want, "chaos");
    assert_eq!(model.query().unwrap()["collapse"], true);
    model.exchange_editor_mut().unwrap().collapse = false;
    model.exchange_status = Some("any".into());
    for (min, max) in [("5", "3"), ("", "0"), ("1.5", ""), ("1000000001", "")] {
        let editor = model.exchange_editor_mut().unwrap();
        editor.min = min.into();
        editor.max = max.into();
        assert!(model.query().is_err());
    }
    let editor = model.exchange_editor_mut().unwrap();
    editor.min = "3".into();
    editor.max = "12".into();
    let query = model.query().unwrap();
    assert_eq!(
        query,
        json!({"op":"exchange_search","have":["exalted"],"want":["divine","chaos"],
        "status":"any","collapse":false,"league":model.league,"stock":{"min":3,"max":12}})
    );
    let saved = serde_json::to_string(&saved::SavedSearch::capture(&model).unwrap()).unwrap();
    assert!(!saved.contains("Annulment"));
    catalog.currencies.reverse();
    for changed in [false, true] {
        model.dismiss();
        let id = model
            .begin_saved(serde_json::from_str(&saved).unwrap(), &gate)
            .unwrap();
        if changed {
            catalog.currencies[2].text = "Other Orb".into();
        }
        assert!(model.catalog_loaded(id, catalog.clone()));
        if changed {
            assert!(model.apply_pending_search().is_err());
            assert!(model.search().is_err());
        } else {
            assert_eq!(model.apply_pending_search(), Ok(true));
            assert_eq!(model.query().unwrap(), query);
            model.exchange_editor_mut().unwrap().swap();
            assert_eq!(model.query().unwrap()["have"], query["want"]);
        }
    }
}

#[test]
fn exchange_sorts_a_single_pair_per_unit_locally_and_preserves_mixed_offers() {
    let mut model = EvaluateModel::default();
    let gate = Default::default();
    let id = model.begin_exchange(&gate).unwrap();
    model.catalog_loaded(id, exchange_catalog());
    toggle_currency(&mut model, Side::Want, "divine");
    let id = model.generation;
    let mut results = Results {
        listings: vec![
            Listing {
                amount: 4.,
                lot: Some(1.),
                stock: Some(30),
                ..Default::default()
            },
            Listing {
                amount: 5.,
                lot: Some(2.),
                stock: Some(10),
                ..Default::default()
            },
        ],
        ..Default::default()
    };
    model.searched(id, results.clone());
    assert_eq!(model.results.as_ref().unwrap().listings[0].amount, 5.);
    model.sort_by(ListingSort::Stock);
    assert_eq!(model.results.as_ref().unwrap().listings[0].amount, 4.);
    assert_eq!(model.generation, id);
    assert!(!model.results_stale);
    toggle_currency(&mut model, Side::Have, "chaos");
    results.listings.reverse();
    model.searched(model.generation, results);
    assert_eq!(model.results.as_ref().unwrap().listings[0].amount, 5.);
}

#[test]
fn trade_links_open_editable_drafts_and_do_not_replace_the_search_on_error() {
    use crate::data::market_link::MarketLink;
    let gate = Default::default();
    let mut model = EvaluateModel::new("Current".into());
    let catalog = json!({
        "items":[{"base":"Gold Ring"}], "league":"Standard",
        "leagues":[{"id":"Standard","text":"Standard"},{"id":"Current","text":"Current"}],
        "search_options":{"status":[{"id":"securable","text":"Instant"}]},
        "stats":[{"id":"explicit.life","text":"# Life","numeric":true},
                 {"id":"explicit.skill","text":"Skill","numeric":false,"options":[{"id":"n:7","text":"Fire"}]}]
    });
    let draft = json!({
        "item":{"base":"Gold Ring"},"status":"securable","min_price":1.25,"max_price":7,
        "ungrouped":true,"item_level":{"min":10},"groups":[{"mode":"count","min":1,
            "filters":[{"id":"explicit.life","min":45.5,"disabled":false},
                {"id":"explicit.skill","option":"n:7","disabled":true}]}]
    });
    let item = |market: &Value| {
        serde_json::from_value::<MarketLink>(json!({"market":market,"catalog":catalog})).unwrap()
    };
    model.import_link(item(&draft), &gate).unwrap();
    assert!(model.visible && !model.loading && model.results.is_none());
    let query = model.query().unwrap();
    assert_eq!(query["league"], "Current");
    assert_eq!(query["min_price"], 1.25);
    assert_eq!(query["ungrouped"], true);
    assert_eq!(
        query["groups"][0]["filters"],
        json!([{"id":"explicit.life","min":45.5}])
    );
    let export = model.export_link().unwrap();
    assert_eq!(
        export["market"]["groups"][0]["filters"][1],
        draft["groups"][0]["filters"][1]
    );
    let mut bad = draft.clone();
    bad["groups"][0]["filters"][1]["option"] = json!("n:8");
    assert!(model.import_link(item(&bad), &gate).is_err());
    bad = draft.clone();
    bad["min_price"] = json!(10);
    assert!(model.import_link(item(&bad), &gate).is_err());
    assert_eq!(model.query().unwrap(), query);
    let bytes = serde_json::to_vec(&saved::SavedSearch::capture(&model).unwrap()).unwrap();
    model.dismiss();
    let id = model
        .begin_saved(serde_json::from_slice(&bytes).unwrap(), &gate)
        .unwrap();
    assert!(model.catalog_loaded(id, serde_json::from_value(catalog).unwrap()));
    assert_eq!(model.apply_pending_search(), Ok(true));
    assert_eq!(model.export_link().unwrap(), export);
}

#[test]
fn trade_link_exchange_preserves_pair_order_and_stock() {
    use crate::data::market_link::{ExchangeDraft, MarketLink};
    let mut model = EvaluateModel::default();
    let draft = json!({"have":["chaos","exalted"],"want":["divine"],
        "stock":{"min":4,"max":6},"status":"any","collapse":true});
    let exchange: ExchangeDraft = serde_json::from_value(draft.clone()).unwrap();
    model
        .import_link(
            MarketLink::Exchange {
                catalog: exchange_catalog(),
                exchange,
            },
            &Default::default(),
        )
        .unwrap();
    assert!(model.visible && !model.loading && model.results.is_none());
    let export = model.export_link().unwrap();
    for key in ["have", "want", "stock", "status", "collapse"] {
        assert_eq!(export["exchange"][key], draft[key]);
    }
}

#[test]
fn market_requires_a_catalog_selection_and_never_restores_while_typing() {
    let gate = Default::default();
    let mut model = EvaluateModel::new(String::new());
    let id = model.begin_market(&gate).unwrap();
    assert!(model.catalog_loaded(id, market_catalog()));
    let finder = model.finder.as_mut().unwrap();
    finder.text = "gOlD".into();
    finder.edited();
    assert_eq!(finder.suggestions().count(), 2);
    assert!(model.query().is_err());
    assert!(model.finder.as_mut().unwrap().select(0));
    let query = model.query().unwrap();
    assert_eq!(query["item"], json!({"base":"Gold Ring"}));
    assert!(query.get("max_price").is_none());
    assert!(model.restore().is_none());
    for cap in ["-1", "0", ".", "NaN", "1000000001"] {
        model.finder.as_mut().unwrap().max_price = cap.into();
        assert!(model.query().is_err());
    }
    let finder = model.finder.as_mut().unwrap();
    finder.text = "Missing".into();
    finder.edited();
    assert!(finder.selected().is_none());
    assert!(!finder.select(0));
    model.dismiss();
    assert!(!model.catalog_loaded(id, market_catalog()));
}

#[test]
fn market_stats_load_on_demand_and_favorites_rebind_by_id_not_position() {
    let gate = Default::default();
    let mut model = EvaluateModel::new(String::new());
    let id = model.begin_market(&gate).unwrap();
    let mut catalog = market_catalog();
    model.catalog_loaded(id, catalog.clone());
    let finder = model.finder.as_mut().unwrap();
    finder.text = "Gold".into();
    finder.edited();
    finder.select(0);
    finder.max_price = "5".into();
    assert!(!finder.open_stats());
    model.retry_at = Some(std::time::Instant::now() + std::time::Duration::from_secs(60));
    assert!(!model.can_add_stat());
    catalog.stats = vec![
        MarketStat {
            options: vec![],
            id: "implicit.life".into(),
            text: "# to maximum Life".into(),
            numeric: true,
        },
        MarketStat {
            options: vec![],
            id: "explicit.life".into(),
            text: "# to maximum Life".into(),
            numeric: true,
        },
        MarketStat {
            options: vec![],
            id: "explicit.immune".into(),
            text: "Immune to Curses".into(),
            numeric: false,
        },
    ];
    model.invalidate();
    assert!(!model.catalog_loaded(id, catalog.clone()));
    assert!(model.catalog_loaded(model.generation, catalog.clone()));
    assert!(model.query().is_err());
    let finder = model.finder.as_mut().unwrap();
    assert_eq!(finder.max_price, "5");
    assert_eq!(finder.selected().unwrap().base, "Gold Ring");
    finder.stat_text = Some("life expl max".into());
    finder.edited();
    assert_eq!(finder.stat_suggestions().count(), 1);
    assert!(finder.select(0));
    finder.groups.current_mut().filters[0].min = "30".into();
    finder.groups.current_mut().filters[0].max = "25".into();
    assert!(model.can_add_stat());
    model.retry_at = None;
    assert!(model.query().is_err());
    let finder = model.finder.as_mut().unwrap();
    finder.groups.current_mut().filters[0].max = "57.5".into();
    assert!(finder.open_stats());
    assert_eq!(finder.stat_suggestions().count(), 2);
    finder.stat_text = Some("immune".into());
    finder.edited();
    assert!(finder.select(0));
    let query = model.query().unwrap();
    assert_eq!(
        query["groups"][0]["filters"],
        json!([{"id":"explicit.life","min":30.0,"max":57.5},{"id":"explicit.immune"}])
    );
    let saved = serde_json::to_value(saved::SavedSearch::capture(&model).unwrap()).unwrap();
    catalog.stats.reverse();
    for change in ["order", "missing", "shape", "label"] {
        model.dismiss();
        let id = model
            .begin_saved(serde_json::from_value(saved.clone()).unwrap(), &gate)
            .unwrap();
        assert!(model.needs_stat_catalog());
        let mut next = catalog.clone();
        match change {
            "missing" => {
                next.stats.remove(1);
            }
            "shape" => next.stats[1].numeric = false,
            "label" => next.stats[1].text = "# to maximum Mana".into(),
            _ => {}
        }
        assert!(model.catalog_loaded(id, next));
        if change == "order" {
            assert_eq!(model.apply_pending_search(), Ok(true));
            assert_eq!(model.query().unwrap(), query);
            let finder = model.finder.as_mut().unwrap();
            assert!(finder.remove_stat(0));
            assert!(finder.remove_stat(0));
            assert!(model.query().unwrap().get("groups").is_none());
        } else {
            assert!(model.apply_pending_search().is_err());
            assert!(model.search().is_err());
        }
    }
}

#[test]
fn grouped_search_restores_bounds_disabled_rows_and_option_identity() {
    let gate = Default::default();
    let mut model = EvaluateModel::new(String::new());
    let id = model.begin_market(&gate).unwrap();
    let mut catalog = market_catalog();
    catalog.search_options.insert(
        "rarity".into(),
        vec![Choice {
            id: Some("rare".into()),
            text: "Rare".into(),
        }],
    );
    catalog.stats = vec![
        MarketStat {
            id: "explicit.life".into(),
            text: "# Life".into(),
            numeric: true,
            options: vec![],
        },
        MarketStat {
            id: "explicit.kind".into(),
            text: "Kind".into(),
            numeric: false,
            options: vec![
                CatalogChoice {
                    id: "n:7".into(),
                    text: "Fire".into(),
                },
                CatalogChoice {
                    id: "s:7".into(),
                    text: "Cold".into(),
                },
            ],
        },
    ];
    model.catalog_loaded(id, catalog.clone());
    model.rarity = Some("rare".into());
    model.level.min = "70".into();
    let finder = model.finder.as_mut().unwrap();
    finder.text = "Gold Ring".into();
    finder.edited();
    assert!(finder.select(0));
    assert!(!finder.groups.add());
    assert!(finder.open_stats());
    assert!(finder.select(0));
    let group = finder.groups.current_mut();
    group.filters[0].min = "45".into();
    assert!(group.set_mode(GroupMode::Not));
    assert!(finder.groups.add());
    assert!(finder.groups.current_mut().set_mode(GroupMode::Count));
    for _ in 0..2 {
        assert!(finder.open_stats());
        assert!(finder.select(0));
    }
    assert!(model.query().unwrap_err().contains("Choose a stat option"));
    let group = model.finder.as_mut().unwrap().groups.current_mut();
    group.filters[0].min = "20".into();
    group.filters[0].disabled = true;
    group.filters[1].option = Some(catalog.stats[1].options[0].clone());
    group.max = "2".into();
    assert!(
        model
            .query()
            .unwrap_err()
            .contains("Count exceeds enabled stats")
    );
    model.finder.as_mut().unwrap().groups.current_mut().max = "1".into();
    let query = model.query().unwrap();
    assert_eq!(query["rarity"], "rare");
    assert_eq!(query["item_level"], json!({"min":70}));
    assert_eq!(
        query["groups"],
        json!([
            {"mode":"not","filters":[{"id":"explicit.life","min":45.0}]},
            {"mode":"count","min":1,"max":1,"filters":[{"id":"explicit.kind","option":"n:7"}]}
        ])
    );
    let saved = serde_json::to_string(&saved::SavedSearch::capture(&model).unwrap()).unwrap();
    assert!(!saved.contains("Cold"));
    catalog.stats[1].options.reverse();
    for changed in [false, true] {
        model.dismiss();
        let id = model
            .begin_saved(serde_json::from_str(&saved).unwrap(), &gate)
            .unwrap();
        if changed {
            catalog.stats[1].options[1].text = "Chaos".into();
        }
        assert!(model.catalog_loaded(id, catalog.clone()));
        if changed {
            assert!(model.apply_pending_search().is_err());
            assert!(model.search().is_err());
        } else {
            assert_eq!(model.apply_pending_search(), Ok(true));
            assert_eq!(model.query().unwrap(), query);
            let groups = &mut model.finder.as_mut().unwrap().groups;
            groups.select(1);
            assert_eq!(groups.current().filters[0].min, "20");
            groups.current_mut().filters[0].disabled = false;
            assert_eq!(groups.query().unwrap()[1]["filters"][0]["min"], 20.);
        }
    }
}

#[test]
fn listing_stats_append_atomically_and_only_to_the_chosen_market_generation() {
    let gate = Default::default();
    let mut model = EvaluateModel::new(String::new());
    let id = model.begin_market(&gate).unwrap();
    let mut catalog = market_catalog();
    model.catalog_loaded(id, catalog.clone());
    let finder = model.finder.as_mut().unwrap();
    finder.text = "Gold".into();
    finder.edited();
    assert!(finder.select(0));
    let results = Results {
        listings: vec![
            Listing {
                stat_ids: vec!["explicit.life".into(), "implicit.life".into()],
                ..Default::default()
            },
            Listing {
                stat_ids: vec!["explicit.life".into(), "missing.id".into()],
                ..Default::default()
            },
            Listing {
                stat_ids: vec!["explicit.life".into()],
                ..Default::default()
            },
        ],
        ..Default::default()
    };
    model.searched(id, results.clone());
    let abandoned = model.add_listing_stats(0).unwrap();
    assert!(model.loading && model.adding_listing());
    assert!(model.add_listing_stats(2).is_none());
    model.invalidate();
    assert!(!model.catalog_loaded(abandoned, catalog.clone()));
    assert!(!model.adding_listing());
    model.searched(model.generation, results.clone());
    let failed = model.add_listing_stats(0).unwrap();
    model.failed(failed, "Unavailable".into());
    assert_eq!(model.error.as_deref(), Some("Unavailable"));
    assert!(!model.adding_listing());
    let lazy = model.add_listing_stats(0).unwrap();
    catalog.stats = ["implicit.life", "explicit.life"]
        .into_iter()
        .map(|id| MarketStat {
            id: id.into(),
            text: "# Life".into(),
            numeric: true,
            options: vec![],
        })
        .collect();
    assert!(model.catalog_loaded(lazy, catalog));
    assert!(model.results.is_none());
    assert!(!model.adding_listing());
    let initial = model.query().unwrap();
    assert_eq!(
        initial["groups"],
        json!([{"mode":"and","filters":[{"id":"explicit.life"},{"id":"implicit.life"}]}])
    );
    model.searched(model.generation, results);
    assert_eq!(model.add_listing_stats(1), None);
    assert!(model.error.is_some());
    assert!(model.results.is_some());
    assert_eq!(model.query().unwrap(), initial);
    assert_eq!(model.add_listing_stats(2), None);
    let after = model.query().unwrap();
    assert_eq!(after["groups"][0], initial["groups"][0]);
    assert_eq!(
        after["groups"][1],
        json!({"mode":"and","filters":[{"id":"explicit.life"}]})
    );
    assert!(model.results.is_none() && !model.loading && model.error.is_none());
}

#[test]
fn market_favorite_rebinds_exact_identity_and_limit_or_declines_replay() {
    let gate = Default::default();
    let mut model = EvaluateModel::new(String::new());
    let id = model.begin_market(&gate).unwrap();
    model.catalog_loaded(id, market_catalog());
    let finder = model.finder.as_mut().unwrap();
    finder.text = "Gold".into();
    finder.edited();
    finder.step(1);
    assert!(finder.select(finder.cursor));
    finder.max_price = "1.25".into();
    let mut favorite = saved::SavedSearch::capture(&model).unwrap();
    favorite.folder = Some("Levelling".into());
    let saved = serde_json::to_value(favorite).unwrap();
    assert!(saved.get("text").is_none());
    model.dismiss();
    let id = model
        .begin_saved(serde_json::from_value(saved.clone()).unwrap(), &gate)
        .unwrap();
    let mut catalog = market_catalog();
    catalog.items.reverse();
    catalog.league = "New".into();
    catalog.leagues = vec![League {
        id: "New".into(),
        text: "New".into(),
    }];
    assert!(model.catalog_loaded(id, catalog));
    assert_eq!(model.apply_pending_search(), Ok(true));
    let query = model.search().unwrap();
    assert_eq!(query["op"], "market_search");
    assert_eq!(query["league"], "New");
    assert_eq!(query["item"], json!({"base":"Felt Cap","name":"Goldrim"}));
    assert_eq!(query["max_price"], 1.25);
    assert!(query.get("folder").is_none());
    model.dismiss();
    let id = model
        .begin_saved(serde_json::from_value(saved).unwrap(), &gate)
        .unwrap();
    let mut catalog = market_catalog();
    catalog.items[1].name = None;
    model.catalog_loaded(id, catalog);
    assert!(model.apply_pending_search().is_err());
    assert!(model.search().is_err());
}

#[test]
fn item_misses_release_reload_but_preserve_replacements_and_saved_errors() {
    for action in [ItemAction::Inspect, ItemAction::Evaluate] {
        let stopping = std::sync::atomic::AtomicBool::new(false);
        let gate = retinue_client::reload::Gate::default();
        let mut model = EvaluateModel::default();
        let first = model.try_begin_copy(action, &gate).unwrap();
        assert!(model.item_missed(first));
        let second = model.try_begin_copy(action, &gate).unwrap();
        assert!(!model.item_missed(first));
        assert!(model.copying);
        assert!(model.copied(second, "malformed".into()));
        gate.request();
        assert!(!gate.quiesce_if_idle(true, &stopping));
        assert!(model.item_missed(second));
        assert!(!model.visible && !model.copying);
        assert!(gate.quiesce_if_idle(true, &stopping));
    }
    let mut model = fixture();
    model.visible = true;
    model.text = "Rarity: Rare\nGloom Finger\nGold Ring\n--------".into();
    model.filters[0].enabled = true;
    let saved = saved::SavedSearch::capture(&model).unwrap();
    let id = model.begin_saved(saved, &Default::default()).unwrap();
    assert!(!model.item_missed(id));
    assert!(model.visible && model.error.as_ref().unwrap().contains("saved item"));
}

#[test]
fn item_capture_and_panel_own_reload_even_when_the_game_loses_focus() {
    let gate = retinue_client::reload::Gate::default();
    let stopping = std::sync::atomic::AtomicBool::new(false);
    let mut model = EvaluateModel::default();
    let id = model.try_begin_copy(ItemAction::Inspect, &gate).unwrap();
    gate.request();
    assert!(!gate.quiesce_if_idle(true, &stopping));
    assert!(model.copied(id, "item".into()));
    assert!(!Presentation::default().visible(&model));
    assert!(!gate.quiesce_if_idle(true, &stopping));
    let next = model.try_begin_copy(ItemAction::Evaluate, &gate).unwrap();
    model.failed(next, "no item".into());
    assert!(!gate.quiesce_if_idle(true, &stopping));
    model.dismiss();
    assert!(gate.quiesce_if_idle(true, &stopping));
    assert!(model.try_begin_copy(ItemAction::Inspect, &gate).is_none());
    assert!(!model.copying);
}

#[test]
fn inspection_and_evaluation_own_distinct_item_generations() {
    let mut model = fixture();
    let evaluation = model.evaluation.as_ref().unwrap().as_ref().clone();
    let inspection = Inspection {
        item: evaluation.item.clone(),
        wiki_url: String::new(),
    };
    let old = model.generation;
    let inspect = model.begin_copy(ItemAction::Inspect);
    assert!(!model.copied(old, "late".into()));
    assert!(model.copied(inspect, "item".into()));
    model.evaluated(old, evaluation.clone());
    assert!(model.evaluation.is_none() && model.loading);
    model.inspected(inspect, inspection.clone());
    assert!(model.item().is_some() && !model.loading);
    assert!(model.restore().is_none() && model.predict().is_none());
    let next = model.copy();
    model.inspected(inspect, inspection);
    assert!(model.item().is_none());
    model.evaluated(next, evaluation);
    assert!(model.evaluation.is_some() && model.inspection.is_none());
}

#[test]
fn ambiguous_unique_needs_a_valid_selection() {
    let mut model = fixture();
    let item = &mut model.edit_evaluation().item;
    item.rarity = "Unique".into();
    item.name.clear();
    item.variants = vec!["First".into(), "Second".into()];
    assert!(model.restore().is_none());
    assert!(!model.choose_variant(2));
    assert!(model.choose_variant(1));
    assert_eq!(model.restore().unwrap()["variant"], "Second");
}

#[test]
fn exchange_is_independent_of_equipment_preferences_and_history() {
    let data: Value = serde_json::from_str(include_str!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/tests/fixtures/evaluate-exchange.json"
    )))
    .unwrap();
    let mut model = EvaluateModel::new("Standard".into());
    model.currency = Some("divine".into());
    model.evaluated(
        0,
        serde_json::from_value(data["evaluation"].clone()).unwrap(),
    );
    let (id, request) = model.predict().unwrap();
    assert!(!model.predicting);
    assert_eq!(request["currency"], "exalted");
    assert_eq!(request["exchange"], true);
    let request = model.query().unwrap();
    assert_eq!(request["filters"], json!([{"id":"stock", "min":5.0}]));
    assert_eq!(request["status"], "online");
    assert_eq!(request["currency"], "exalted");
    assert!(request.get("indexed").is_none());
    assert_eq!(model.exchange_quantity(), 5);
    model.filters[0].min = "3".into();
    assert_eq!(model.exchange_quantity(), 3);
    assert_eq!(model.query().unwrap()["filters"][0]["min"], 3.0);
    model.filters[0].min = "1.2".into();
    assert!(model.query().is_err());
    model.filters[0].min.clear();
    assert_eq!(model.exchange_quantity(), 1);
    model.results = Some(serde_json::from_value(data["results"].clone()).unwrap());
    assert_eq!(model.price_note(0).as_deref(), Some("~price 95/2 exalted"));
    model.results.as_mut().unwrap().listings[0].amount = 96.;
    assert_eq!(model.price_note(0).as_deref(), Some("~price 48/1 exalted"));
    assert!(model.price_note(2).is_none());
    model.predicted(id, None);
    model.sort_by(ListingSort::Stock);
    assert_eq!(model.query().unwrap()["sort_by"], "stock");
    model.copy();
    model.predicted(
        id,
        Some(serde_json::from_value(data["estimate"].clone()).unwrap()),
    );
    assert!(model.estimate.is_none());
    assert_eq!(model.status, "securable");
    assert_eq!(model.currency.as_deref(), Some("divine"));
}

#[test]
fn estimate_details_preserve_quote_and_edited_bounds() {
    let mut model = fixture();
    model.estimate = Some(Estimate {
        amount: 40.,
        ..Default::default()
    });
    model.filters[0].enabled = false;
    model.filters[0].min = "38".into();
    let (id, request) = model.toggle_estimate().unwrap();
    assert_eq!(request["details"], true);
    assert!(model.details_pending && model.expanded_estimate);
    model.predicted(
        id,
        Some(Estimate {
            suggested_filters: vec!["explicit.stat_3299347043".into()],
            ..Default::default()
        }),
    );
    assert!(model.apply_suggestions());
    assert_eq!(model.filters[0].min, "38");
    assert_eq!(model.estimate.as_ref().unwrap().amount, 40.);
    assert!(model.toggle_estimate().is_none());
    assert!(!model.expanded_estimate);
    assert!(model.toggle_estimate().is_none());
    model.clear_prediction();
    assert!(!model.expanded_estimate);
}

#[test]
fn currency_request_tracks_results_estimate_scale_and_generation() {
    let mut model = EvaluateModel {
        generation: 4,
        results: Some(Results {
            listings: vec![Listing {
                currency: "exalted".into(),
                amount: 12.0,
                ..Default::default()
            }],
            ..Default::default()
        }),
        estimate: Some(Estimate {
            currency: "divine".into(),
            amount: 2.0,
            ..Default::default()
        }),
        ..Default::default()
    };
    let request = model.currency_request(1.25);
    assert_eq!(
        request,
        crate::domain::currency::Request::new(["exalted".into(), "divine".into()], 25, 4)
    );
    assert_eq!(model.results.as_ref().unwrap().listings[0].amount, 12.0);
    model.generation += 1;
    assert_ne!(request, model.currency_request(1.25));
}

fn paged_model() -> EvaluateModel {
    let mut m = EvaluateModel::default();
    m.searched(
        0,
        Results {
            search_id: "search".into(),
            returned: 25,
            next_offset: Some(0),
            ..Results::default()
        },
    );
    m
}

fn page(offset: u32, end: u32, next: Option<u32>) -> ListingPage {
    ListingPage {
        search_id: "search".into(),
        offset,
        next_offset: next,
        listings: (offset..end)
            .map(|i| Listing {
                id: i.to_string(),
                ..Listing::default()
            })
            .collect(),
    }
}

fn rates(pairs: &[(&str, f64)]) -> Vec<ListingRate> {
    pairs
        .iter()
        .map(|(name, value)| ListingRate {
            currency: (*name).into(),
            factor: *value,
        })
        .collect()
}

#[test]
fn mixed_prices_keep_asks_and_revert_to_server_order_on_partial_coverage() {
    let mut model = paged_model();
    let mut first = page(0, 10, Some(10));
    for (i, row) in first.listings.iter_mut().enumerate() {
        row.amount = (i + 1) as f64;
        row.currency = if i % 2 == 0 { "exalted" } else { "divine" }.into();
    }
    model.fetch(0, 8).unwrap();
    model.fetched(0, first);
    let request = model.comparison_request().unwrap();
    assert_eq!(request.currencies, ["exalted", "divine"]);
    model.compared(request.clone(), rates(&[("divine", 50.), ("exalted", 1.)]));
    let rows = &model.results.as_ref().unwrap().listings;
    assert_eq!(rows[1].id, "2");
    assert_eq!(rows[5].amount, 2.);
    assert_eq!(model.equivalent(&rows[5]), Some(("exalted", 100.)));
    assert_eq!(model.equivalent(&rows[1]), None);
    let mut more = page(10, 11, Some(20));
    more.listings[0].currency = "exalted".into();
    more.listings[0].amount = 100.;
    model.fetch(0, 8).unwrap();
    model.fetched(0, more);
    assert!(model.comparison_request().is_none());
    let rows = &model.results.as_ref().unwrap().listings;
    assert_eq!((&*rows[5].id, &*rows[6].id), ("1", "10"));

    let mut last = page(20, 21, None);
    last.listings[0].currency = "unknown".into();
    last.listings[0].amount = 1.;
    model.fetch(5, 8).unwrap();
    model.fetched(0, last);
    let next = model.comparison_request().unwrap();
    model.compared(request, rates(&[("divine", 99.), ("exalted", 1.)]));
    assert_eq!(
        model.equivalent(&model.results.as_ref().unwrap().listings[1]),
        None
    );
    model.compared(next, rates(&[("divine", 50.), ("exalted", 1.)]));
    let rows = &model.results.as_ref().unwrap().listings;
    assert!(
        rows.iter()
            .enumerate()
            .all(|(i, row)| row.fetched_index == i)
    );
    assert_eq!(model.equivalent(&rows[1]), Some(("exalted", 100.)));
    assert_eq!(model.equivalent(&rows[11]), None);
}

#[test]
fn equivalents_respect_requested_sort_and_skip_exchange_or_single_currency() {
    for sort in [ListingSort::Price, ListingSort::Quality] {
        let mut model = paged_model();
        model.descending = true;
        model.sort = sort;
        let mut rows = page(0, 3, None).listings;
        for row in &mut rows {
            row.amount = 1.;
            row.currency = "exalted".into();
        }
        model.searched(
            0,
            Results {
                listings: rows.clone(),
                ..Default::default()
            },
        );
        assert!(model.comparison_request().is_none());
        rows[2].currency = "divine".into();
        model.searched(
            0,
            Results {
                listings: rows.clone(),
                ..Default::default()
            },
        );
        let request = model.comparison_request().unwrap();
        model.compared(request.clone(), rates(&[("divine", 50.), ("exalted", 1.)]));
        let first = &model.results.as_ref().unwrap().listings[0];
        assert_eq!(first.id, if sort == ListingSort::Price { "2" } else { "0" });
        model.refresh_results();
        model.compared(request, rates(&[("divine", 50.), ("exalted", 1.)]));
        assert!(model.equivalent(&rows[2]).is_none());
        rows[2].lot = Some(2.);
        model.searched(
            model.generation,
            Results {
                listings: rows,
                ..Default::default()
            },
        );
        assert!(model.comparison_request().is_none());
    }
}

#[test]
fn query_refresh_keeps_rows_but_rejects_old_pages_and_searches() {
    let mut model = paged_model();
    model.fetch(0, 8).unwrap();
    model.fetched(0, page(0, 10, Some(10)));
    model.fetch(0, 8).unwrap();
    model.refresh_results();
    assert!(model.results_stale);
    assert_eq!(model.results.as_ref().unwrap().listings.len(), 10);
    assert!(model.fetch(0, 8).is_none());
    model.fetched(0, page(10, 20, None));
    model.searched(0, Results::default());
    assert_eq!(model.results.as_ref().unwrap().listings.len(), 10);
    model.failed(model.generation, "offline".into());
    assert!(model.results_stale);
    assert_eq!(model.results.as_ref().unwrap().listings.len(), 10);
    model.searched(
        model.generation,
        Results {
            search_id: "new-order".into(),
            next_offset: Some(0),
            url: "new-url".into(),
            ..Default::default()
        },
    );
    assert!(model.results_stale);
    assert_eq!(model.trade_url(), Some("new-url"));
    assert_eq!(model.results.as_ref().unwrap().listings.len(), 10);
    assert_eq!(model.fetch(0, 8).unwrap()["search_id"], "new-order");
    model.fetched(model.generation, page(0, 1, None));
    assert!(
        model.fetching,
        "wrong search ID must not commit the replacement"
    );
    model.fetched(
        model.generation,
        ListingPage {
            search_id: "new-order".into(),
            ..page(0, 0, Some(10))
        },
    );
    assert_eq!(model.results.as_ref().unwrap().listings.len(), 10);
    assert_eq!(model.fetch(0, 8).unwrap()["offset"], 10);
    model.fetched(
        model.generation,
        ListingPage {
            search_id: "new-order".into(),
            ..page(10, 12, None)
        },
    );
    assert!(!model.results_stale);
    let rows = &model.results.as_ref().unwrap().listings;
    assert_eq!(
        rows.iter().map(|r| r.id.as_str()).collect::<Vec<_>>(),
        ["10", "11"]
    );
    model.invalidate();
    assert!(model.results.is_none());
    assert!(!model.results_stale);
}

#[test]
fn replacement_error_keeps_rows_but_definitive_empty_replaces_them() {
    let mut model = paged_model();
    model.fetch(0, 8).unwrap();
    model.fetched(0, page(0, 4, None));
    model.refresh_results();
    model.searched(
        model.generation,
        Results {
            search_id: "replacement".into(),
            next_offset: Some(0),
            ..Default::default()
        },
    );
    model.fetch(0, 8).unwrap();
    model.failed(model.generation, "offline".into());
    assert_eq!(model.results.as_ref().unwrap().listings.len(), 4);
    assert!(model.fetch(0, 8).is_none());
    model.refresh_results();
    assert!(model.trade_url().is_none());
    model.searched(model.generation, Results::default());
    assert!(!model.results_stale);
    assert!(model.results.as_ref().unwrap().listings.is_empty());
    assert!(model.fetch(0, 8).is_none());
}

#[test]
fn pages_follow_visible_threshold_and_preserve_server_order() {
    let mut m = paged_model();
    assert_eq!(m.fetch(0, 8).unwrap()["offset"], 0);
    assert!(m.fetch(0, 8).is_none());
    m.fetched(0, page(0, 10, Some(10)));
    assert_eq!(m.fetch(0, 8).unwrap()["offset"], 10);
    m.fetched(0, page(10, 20, Some(20)));
    assert!(m.fetch(0, 8).is_none());
    assert!(m.fetch(9, 8).is_none());
    assert_eq!(m.fetch(10, 8).unwrap()["offset"], 20);
    m.fetched(0, page(20, 25, None));
    assert!(m.fetch(20, 8).is_none());
    assert_eq!(
        m.results
            .unwrap()
            .listings
            .iter()
            .map(|l| l.id.clone())
            .collect::<Vec<_>>(),
        (0..25).map(|i| i.to_string()).collect::<Vec<_>>()
    );
}

#[test]
fn deleted_rows_advance_and_duplicate_or_stale_replies_do_not_append() {
    let mut m = paged_model();
    m.fetch(0, 8).unwrap();
    m.fetched(0, page(0, 0, Some(10)));
    assert_eq!(m.fetch(0, 8).unwrap()["offset"], 10);
    m.fetched(0, page(0, 10, Some(10)));
    assert!(m.fetching);
    assert!(m.results.as_ref().unwrap().listings.is_empty());
    m.fetched(0, page(10, 20, Some(20)));
    m.fetched(0, page(10, 20, Some(20)));
    assert_eq!(m.results.as_ref().unwrap().listings.len(), 10);
    m.invalidate();
    m.fetched(0, page(20, 25, None));
    assert!(m.results.is_none());
    assert!(!m.fetching);
}

#[test]
fn failed_fetch_keeps_rows_without_automatic_retry_or_search_error_plaque() {
    let mut m = paged_model();
    m.fetch(0, 8).unwrap();
    m.fetched(0, page(0, 10, Some(10)));
    m.fetch(0, 8).unwrap();
    m.failed(0, "rate limited".into());
    m.retry_at = Some(std::time::Instant::now() + std::time::Duration::from_secs(30));
    assert_eq!(m.results.as_ref().unwrap().listings.len(), 10);
    assert_eq!(m.results.as_ref().unwrap().next_offset, Some(10));
    assert!(m.error.is_none());
    assert_eq!(m.fetch_error.as_deref(), Some("rate limited"));
    assert_eq!(m.retry_after(), 30);
    assert!(m.tick_cooldown());
    assert!(!m.tick_cooldown());
    assert!(m.fetch(9, 8).is_none());
    m.retry_at = Some(std::time::Instant::now());
    assert!(m.tick_cooldown());
    assert!(m.fetch(9, 8).is_none());
    m.invalidate();
    assert!(m.fetch_error.is_none());
}

#[test]
fn cooldown_wakes_at_display_boundary_and_stops_when_finished() {
    let now = std::time::Instant::now();
    let mut model = EvaluateModel::default();
    assert_eq!(model.cooldown_deadline(now), None);
    model.retry_at = Some(now + std::time::Duration::from_millis(2500));
    model.cooldown_display = 3;
    assert_eq!(
        model.cooldown_deadline(now),
        Some(now + std::time::Duration::from_millis(500))
    );
    let late = now + std::time::Duration::from_secs(4);
    assert_eq!(model.cooldown_deadline(late), Some(late));
    model.cooldown_display = 0;
    assert_eq!(model.cooldown_deadline(late), None);
}

#[test]
fn prediction_survives_search_edits_but_not_a_new_item_league_or_close() {
    let mut m = EvaluateModel::default();
    m.league = "A".into();
    m.evaluation = Some(
        Evaluation {
            prediction_available: true,
            ..Evaluation::default()
        }
        .into(),
    );
    let (first, request) = m.predict().unwrap();
    assert_eq!(request["league"], "A");
    m.invalidate();
    let estimate = || {
        Some(Estimate {
            amount: 40.0,
            currency: "exalted".into(),
            ..Default::default()
        })
    };
    m.predicted(first, estimate());
    assert_eq!(m.estimate.as_ref().unwrap().amount, 40.0);
    m.failed(m.generation, "search failed".into());
    assert!(m.estimate.is_some());
    m.league = "B".into();
    let (second, _) = m.predict().unwrap();
    m.predicted(first, estimate());
    assert!(m.predicting);
    assert!(m.estimate.is_none());
    m.predicted(second, None);
    assert!(!m.predicting);
    assert_eq!(m.error.as_deref(), Some("search failed"));
    let (third, _) = m.predict().unwrap();
    m.copy();
    m.predicted(third, estimate());
    assert!(m.estimate.is_none());
    m.evaluation = Some(
        Evaluation {
            prediction_available: true,
            ..Evaluation::default()
        }
        .into(),
    );
    let (last, _) = m.predict().unwrap();
    m.dismiss();
    m.predicted(last, estimate());
    assert!(m.estimate.is_none());
}
fn fixture() -> EvaluateModel {
    let data: Value = serde_json::from_slice(include_bytes!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/tests/fixtures/evaluate-reference.json"
    )))
    .unwrap();
    let mut model = EvaluateModel::new(String::new());
    model.evaluated(
        0,
        serde_json::from_value(data["evaluation"].clone()).unwrap(),
    );
    model
}

#[test]
fn profile_recipes_are_item_scoped_and_never_replace_saved_filters() {
    use crate::data::evaluation::{ProfileCategory, ProfileSelection};
    let mut model = fixture();
    model.visible = true;
    model.text = "Rarity: Rare\nGloom Finger\nGold Ring\n--------\nItem Level: 82".into();
    let index = model.profiles.add().unwrap();
    let id = model.profiles.rules[index].id;
    model.profiles.defaults[ProfileCategory::Nonunique as usize] = id;
    let mut eval = (*model.evaluation.take().unwrap()).clone();
    eval.item.profile_category = Some(ProfileCategory::Nonunique);
    let rows: Vec<_> = (0..eval.item.modifiers.len())
        .map(|i| json!({"enabled":i==0, "bounds":{"min":72,"max":88}}))
        .collect();
    let selection: ProfileSelection = serde_json::from_value(json!({"id":1,"rows":rows})).unwrap();
    eval.item.custom_profiles = vec![selection];
    model.evaluated(model.generation, eval.clone());
    assert_eq!(model.profile, Some(id));
    assert!(model.filters[0].enabled);
    assert_eq!(model.filters[0].min, "72");
    assert_eq!(model.filters[0].max, "88");
    assert!(!model.filters[1].enabled);
    let query = model.query().unwrap();
    let saved = saved::SavedSearch::capture(&model).unwrap();
    model.profiles.rules[index].copy = true;
    model.filters[0].enabled = false;
    model.apply_profile(id);
    assert!(!model.filters[0].enabled);
    eval.item.custom_profiles[0].rows.pop();
    model.evaluated(model.generation, eval.clone());
    assert_eq!(model.profile, Some(Profile::Quick));
    assert!(!model.item().unwrap().profiles.contains(&id));
    eval.item.profile_category = Some(ProfileCategory::Unique);
    eval.item.custom_profiles.clear();
    let mut replay = EvaluateModel::new(model.league.clone());
    let gen_id = replay.begin_saved(saved, &Default::default()).unwrap();
    replay.evaluated(gen_id, eval);
    assert_eq!(replay.profile, Some(Profile::Exact));
    assert_eq!(replay.apply_pending_search(), Ok(true));
    assert_eq!(replay.profile, None);
    assert_eq!(replay.query().unwrap(), query);
}

#[test]
fn saved_filters_survive_new_league_and_reordered_rows_without_reusing_results() {
    let mut model = fixture();
    model.text = "Rarity: Rare\nGloom Finger\nGold Ring\n--------\nItem Level: 82".into();
    model.visible = true;
    model.filters[0] = Filter {
        enabled: true,
        min: "72".into(),
        max: "88".into(),
    };
    model.conditions[0] = false;
    model.level.enabled = true;
    model.indexed = Some("1hour".into());
    model.currency = Some("exalted_divine".into());
    model.sort = ListingSort::ItemLevel;
    model.descending = true;
    model.results = Some(Results {
        search_id: "expiring-id".into(),
        ..Default::default()
    });
    let mut original = model.query().unwrap();
    let saved = saved::SavedSearch::capture(&model).unwrap();
    let raw = serde_json::to_string(&saved).unwrap();
    assert!(!raw.contains("expiring-id"));
    let mut evaluation = (*model.evaluation.take().unwrap()).clone();
    evaluation.item.modifiers[0].hidden = true;
    evaluation.item.modifiers.reverse();
    evaluation.leagues[0].id = "Next league".into();
    evaluation.league = "Next league".into();
    let mut replay = EvaluateModel::new("Next league".into());
    let id = replay
        .begin_saved(serde_json::from_str(&raw).unwrap(), &Default::default())
        .unwrap();
    assert!(replay.visible && replay.loading && !replay.copying);
    replay.evaluated(id, evaluation);
    assert_eq!(replay.apply_pending_search(), Ok(true));
    original["league"] = "Next league".into();
    assert_eq!(replay.query().unwrap(), original);
    assert!(replay.filters[2].enabled && !replay.filters[0].enabled);
    assert_eq!(replay.apply_pending_search(), Ok(false));
}

#[test]
fn saved_search_cannot_lose_a_modifier_or_apply_to_a_later_copy() {
    let mut model = fixture();
    model.visible = true;
    model.text = "Rarity: Rare\nGloom Finger\nGold Ring\n--------".into();
    model.filters[0].enabled = true;
    let saved = saved::SavedSearch::capture(&model).unwrap();
    let gate = retinue_client::reload::Gate::default();
    let original = (**model.evaluation.as_ref().unwrap()).clone();
    let mut changed = original.clone();
    changed.item.modifiers[0].supported = false;
    let id = model.begin_saved(saved.clone(), &gate).unwrap();
    model.evaluated(id, changed);
    assert!(model.apply_pending_search().is_err());
    assert!(model.search().is_err() && model.restore().is_none());
    assert!(model.error.as_deref().unwrap().contains("modifier"));
    let old = model.begin_saved(saved, &gate).unwrap();
    let new = model.try_begin_copy(ItemAction::Evaluate, &gate).unwrap();
    model.evaluated(old, original.clone());
    assert!(model.evaluation.is_none());
    model.copied(new, "other item".into());
    model.evaluated(new, original);
    assert_eq!(model.apply_pending_search(), Ok(false));
    assert!(!model.filters[0].enabled);
}

#[test]
fn saved_exchange_restores_stock_and_quote_without_changing_equipment_preferences() {
    let data: Value = serde_json::from_str(include_str!(
        "../../../../tests/fixtures/evaluate-exchange.json"
    ))
    .unwrap();
    let mut model = EvaluateModel::new("Standard".into());
    model.text = "Rarity: Currency\nDivine Orb\n--------\nStack Size: 5/10".into();
    model.visible = true;
    model.evaluated(
        0,
        serde_json::from_value(data["evaluation"].clone()).unwrap(),
    );
    model.quote = Some("chaos".into());
    model.filters[0].min = "8".into();
    let original = model.query().unwrap();
    let saved = saved::SavedSearch::capture(&model).unwrap();
    let mut replay = EvaluateModel::new("Standard".into());
    replay.currency = Some("other".into());
    let id = replay.begin_saved(saved, &Default::default()).unwrap();
    replay.evaluated(
        id,
        serde_json::from_value(data["evaluation"].clone()).unwrap(),
    );
    assert_eq!(replay.apply_pending_search(), Ok(true));
    assert_eq!(replay.query().unwrap(), original);
    assert_eq!(replay.currency.as_deref(), Some("other"));
}

#[test]
fn profile_selection_survives_filter_edits_and_searches() {
    let mut model = fixture();
    assert_eq!(model.profile, Some(Profile::Quick));
    model.edit_evaluation().item.profiles.push(Profile::Exact);
    model.apply_profile(Profile::Exact);
    model.invalidate();
    assert_eq!(model.profile, Some(Profile::Exact));
    assert!(model.filters.iter().all(|filter| filter.enabled));
    model.filters[0].enabled = false;
    model.filters[1].min = "30".into();
    model.invalidate();
    assert_eq!(model.profile, Some(Profile::Exact));
    model.apply_profile(Profile::Broad);
    model.invalidate();
    assert_eq!(model.profile, Some(Profile::Broad));
    assert!(!model.filters[0].enabled);
    assert!(model.filters[1].enabled);
    model.search().unwrap();
    assert_eq!(model.profile, Some(Profile::Broad));
    model.searched(model.generation, Results::default());
    assert_eq!(model.profile, Some(Profile::Broad));
    model.copy();
    assert_eq!(model.profile, None);
}

#[test]
fn refresh_preserves_rows_until_listings_resolve_and_clears_them_on_filter_edit() {
    let mut m = fixture();
    let old = Results {
        search_id: "old".into(),
        listings: page(0, 3, None).listings,
        ..Results::default()
    };
    m.results = Some(old);
    let request = m.search().unwrap();
    assert_eq!(request["refresh"], true);
    assert!(m.loading);
    assert_eq!(m.results.as_ref().unwrap().listings.len(), 3);
    m.failed(m.generation, "upstream unavailable".into());
    assert!(m.error.is_none());
    assert_eq!(m.results.as_ref().unwrap().listings.len(), 3);
    m.search().unwrap();
    m.searched(
        m.generation,
        Results {
            search_id: "new".into(),
            next_offset: Some(0),
            ..Results::default()
        },
    );
    assert_eq!(m.results.as_ref().unwrap().search_id, "old");
    assert_eq!(m.fetch(0, 8).unwrap()["search_id"], "new");
    m.fetched(
        m.generation,
        ListingPage {
            search_id: "new".into(),
            ..page(0, 0, None)
        },
    );
    assert_eq!(m.results.as_ref().unwrap().search_id, "new");
    assert!(m.results.as_ref().unwrap().listings.is_empty());
    m.invalidate();
    assert!(m.results.is_none());
    assert_eq!(m.search().unwrap()["refresh"], true);
}

#[test]
fn exact_profile_keeps_merged_modifiers_and_unranked_properties_off() {
    let mut model = fixture();
    let item = &mut model.edit_evaluation().item;
    item.profiles.push(Profile::Exact);
    item.modifiers[0].section = "property".into();
    item.modifiers[0].quick_selected = true;
    item.modifiers[0].exact_selected = true;
    item.modifiers[1].exact_selected = false;
    item.modifiers[2].section = "property".into();
    item.modifiers[2].exact_selected = false;
    model.apply_profile(Profile::Exact);
    assert_eq!(
        model.filters.iter().map(|f| f.enabled).collect::<Vec<_>>(),
        vec![true, false, false]
    );
    model.apply_profile(Profile::Broad);
    assert_eq!(
        model.filters.iter().map(|f| f.enabled).collect::<Vec<_>>(),
        vec![true, false, false]
    );
}

#[test]
fn profile_is_not_inferred_from_manually_selected_filters() {
    let mut model = fixture();
    for filter in &mut model.filters {
        filter.enabled = true;
    }
    model.invalidate();
    assert_eq!(model.profile, Some(Profile::Quick));
    model.apply_profile(Profile::Broad);
    for filter in &mut model.filters {
        filter.enabled = false;
    }
    model.invalidate();
    assert_eq!(model.profile, Some(Profile::Broad));
    let evaluation = model.evaluation.as_deref().unwrap().clone();
    model.evaluated(model.generation.wrapping_sub(1), evaluation.clone());
    assert_eq!(model.profile, Some(Profile::Broad));
    model.evaluated(model.generation, evaluation);
    assert_eq!(model.profile, Some(Profile::Quick));
}

#[test]
fn profile_bounds_are_supplied_by_daemon_for_every_row() {
    let cases: Vec<Value> = serde_json::from_slice(include_bytes!(concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../test/fixtures/poe2_trade_profiles.json"
    )))
    .unwrap();
    for case in cases {
        let mut model = fixture();
        let mut row = case["modifier"].clone();
        row["key"] = json!("profile-test");
        row["text"] = case["name"].clone();
        row["supported"] = json!(true);
        row["exact_selected"] = json!(true);
        row["ranges"] = case["expected"].clone();
        let mut evaluation = std::sync::Arc::unwrap_or_clone(model.evaluation.take().unwrap());
        evaluation.item.profiles.push(Profile::Exact);
        evaluation.item.modifiers = vec![serde_json::from_value(row).unwrap()];
        model.evaluated(0, evaluation);
        let expected = |profile: &str, bound: &str| {
            case["expected"][profile][bound]
                .as_f64()
                .map(number)
                .unwrap_or_default()
        };
        assert_eq!(model.filters[0].min, expected("allmods", "min"));
        assert_eq!(model.filters[0].max, expected("allmods", "max"));
        for enabled in [false, true] {
            model.filters[0] = Filter {
                enabled,
                min: "999".into(),
                max: "999".into(),
            };
            for _ in 0..2 {
                model.apply_profile(Profile::Broad);
                assert_eq!(model.filters[0].enabled, enabled);
                assert_eq!(model.filters[0].min, expected("fuzzy", "min"));
                assert_eq!(model.filters[0].max, expected("fuzzy", "max"));
            }
        }
        model.apply_profile(Profile::Exact);
        assert!(model.filters[0].enabled);
        assert_eq!(model.filters[0].min, expected("allmods", "min"));
        assert_eq!(model.filters[0].max, expected("allmods", "max"));
        let query = model.search().unwrap();
        for bound in ["min", "max"] {
            assert_eq!(
                query["filters"][0][bound].as_f64(),
                case["expected"]["allmods"][bound].as_f64()
            );
        }
    }
}

#[test]
fn category_defaults_and_profile_inclusion_come_from_daemon() {
    let mut model = fixture();
    assert_eq!(model.profile, Some(Profile::Quick));
    assert!(!model.base);
    assert!(!model.level.enabled);
    assert!(model.filters.iter().all(|f| !f.enabled));
    model.apply_profile(Profile::Exact);
    assert_eq!(model.profile, Some(Profile::Quick));

    let mut evaluation = std::sync::Arc::unwrap_or_clone(model.evaluation.take().unwrap());
    evaluation.item.profiles = vec![Profile::Base, Profile::Quick, Profile::Broad];
    evaluation.item.default_profile = Some(Profile::Base);
    evaluation.item.modifiers[0].base_selected = true;
    evaluation.item.modifiers[1].quick_selected = true;
    model.evaluated(model.generation, evaluation);
    assert_eq!(model.profile, Some(Profile::Base));
    assert!(model.base && model.level.enabled);
    assert_eq!(model.level.min, "82");
    assert_eq!(
        model.filters.iter().map(|f| f.enabled).collect::<Vec<_>>(),
        [true, false, false]
    );
    model.apply_profile(Profile::Quick);
    assert!(!model.base && !model.level.enabled);
    assert_eq!(
        model.filters.iter().map(|f| f.enabled).collect::<Vec<_>>(),
        [false, true, false]
    );
    model.apply_profile(Profile::Broad);
    assert!(model.filters[1].enabled);
}

#[test]
fn query_options_match_metadata_and_disabled_fields_stay_out() {
    let mut model = fixture();
    let query = model.search().unwrap();
    assert_eq!(query["status"], "securable");
    assert_eq!(query["rarity"], "rare");
    assert_eq!(query["sort"], "asc");
    assert_eq!(query["conditions"], json!(["modifiable"]));
    assert!(query.get("item_level").is_none());
    assert!(query["currency"].is_null());
    assert!(!query.as_object().unwrap().contains_key("online"));
    model.loading = false;
    model.status = "any".into();
    model.currency = Some("divine".into());
    model.indexed = Some("1day".into());
    model.rarity = None;
    model.descending = true;
    model.conditions[0] = false;
    model.level.enabled = true;
    model.level.min = "70".into();
    model.level.max = "85".into();
    let query = model.search().unwrap();
    assert_eq!(query["status"], "any");
    assert!(query["rarity"].is_null());
    assert_eq!(query["currency"], "divine");
    assert_eq!(query["indexed"], "1day");
    assert_eq!(query["conditions"], json!([]));
    assert_eq!(query["sort"], "desc");
    assert_eq!(query["item_level"], json!({"min":70,"max":85}));
}

#[test]
fn switching_headers_refreshes_the_query_without_losing_visible_results() {
    let mut model = fixture();
    model.results = Some(Results::default());
    for (column, key, order) in [
        (ListingSort::Quality, "quality", "desc"),
        (ListingSort::Quality, "quality", "asc"),
        (ListingSort::Listed, "indexed", "desc"),
    ] {
        model.sort_by(column);
        assert!(model.results.is_some() && model.results_stale);
        let request = model.search().unwrap();
        assert_eq!(request["sort_by"], key);
        assert_eq!(request["sort"], order);
    }
    model.copy();
    assert_eq!(model.sort, ListingSort::Price);
    assert!(!model.descending);
}

#[test]
fn invalid_level_does_not_start_or_discard_a_search() {
    let mut model = fixture();
    model.results = Some(Results::default());
    model.level.enabled = true;
    for value in ["NaN", "0", "101", "40.5"] {
        model.level.min = value.into();
        assert!(model.search().is_err());
        assert!(!model.loading);
        assert!(model.results.is_some());
        assert_eq!(model.generation, 0);
    }
}

#[test]
fn automatic_search_uses_daemon_eligibility_and_budget() {
    for eligible in [false, true] {
        for allowed in [false, true] {
            let mut model = EvaluateModel::default();
            model.evaluation = Some(
                Evaluation {
                    item: Item {
                        auto_search: eligible,
                        ..Item::default()
                    },
                    ..Evaluation::default()
                }
                .into(),
            );
            assert_eq!(
                model.restored(
                    0,
                    Restoration {
                        results: None,
                        auto_search_allowed: allowed
                    },
                    false
                ),
                eligible && allowed
            );
        }
    }
}

#[test]
fn cache_lookup_can_restore_rare_items_during_cooldown_without_searching() {
    let mut model = fixture();
    model.retry_at = Some(std::time::Instant::now() + std::time::Duration::from_secs(60));
    let request = model.restore().unwrap();
    assert_eq!(request["op"], "trade_restore");
    assert!(request.get("refresh").is_none());
    assert!(!model.loading);
    let restored = Restoration {
        results: Some(Results {
            search_id: "cached".into(),
            listings: page(0, 3, Some(10)).listings,
            next_offset: Some(10),
            ..Results::default()
        }),
        auto_search_allowed: false,
    };
    assert!(!model.restored(model.generation, restored, false));
    assert_eq!(model.results.as_ref().unwrap().listings.len(), 3);
    assert_eq!(model.results.as_ref().unwrap().next_offset, Some(10));
    assert!(!model.loading);
    assert!(model.search().is_err());
}

#[test]
fn cache_miss_tracks_only_the_last_automatic_attempt() {
    let mut model = fixture();
    model.edit_evaluation().item.auto_search = true;
    let miss = || Restoration {
        results: None,
        auto_search_allowed: true,
    };
    model.text = "first".into();
    assert!(model.restored(model.generation, miss(), false));
    model.search().unwrap();
    model.failed(model.generation, "upstream failed".into());
    model.restore().unwrap();
    assert!(!model.restored(model.generation, miss(), false));
    model.text = "second".into();
    model.restore().unwrap();
    assert!(model.restored(model.generation, miss(), false));
    model.text = "first".into();
    model.restore().unwrap();
    assert!(model.restored(model.generation, miss(), false));
    model.restore().unwrap();
    assert!(model.restored(model.generation, miss(), true));
}

#[test]
fn cache_miss_on_a_rare_item_waits_for_search_or_a_result_selector() {
    let mut model = fixture();
    model.edit_evaluation().item.auto_search = false;
    let miss = || Restoration {
        results: None,
        auto_search_allowed: true,
    };
    model.restore().unwrap();
    assert!(!model.restored(model.generation, miss(), false));
    assert!(model.results.is_none());
    assert!(!model.loading);
    assert!(model.restored(model.generation, miss(), true));
}

#[test]
fn automatic_budget_denial_is_not_retried_but_empty_cached_results_are_hits() {
    let mut model = fixture();
    model.edit_evaluation().item.auto_search = true;
    let reply = |allowed| Restoration {
        results: None,
        auto_search_allowed: allowed,
    };
    assert!(!model.restored(model.generation, reply(false), false));
    assert!(!model.restored(model.generation, reply(true), false));
    assert!(model.restored(model.generation, reply(true), true));
    let empty: Restoration = serde_json::from_value(json!({
        "auto_search_allowed": true,
        "results": {"search_id":"empty", "url":"", "total":0, "returned":0,
            "listings":[], "next_offset":null}
    }))
    .unwrap();
    assert!(!model.restored(model.generation, empty, true));
    assert_eq!(model.results.as_ref().unwrap().total, 0);
}

#[test]
fn late_cache_lookup_cannot_replace_a_manual_search_or_edited_query() {
    let mut model = fixture();
    let hit = || Restoration {
        results: Some(Results::default()),
        auto_search_allowed: true,
    };
    model.restore().unwrap();
    let old = model.generation;
    assert_eq!(model.search().unwrap()["refresh"], true);
    assert!(!model.restored(old, hit(), false));
    assert!(model.results.is_none());
    assert!(model.loading);
    model.invalidate();
    model.restore().unwrap();
    let old = model.generation;
    model.filters[0].enabled = !model.filters[0].enabled;
    model.invalidate();
    model.restore().unwrap();
    assert!(!model.restored(old, hit(), false));
    assert!(model.results.is_none());
}

#[test]
fn numeric_editor_accepts_transient_values_but_not_malformed_paste() {
    for value in ["", "-", "+", ".", "-.", "-12.5", "1234567890123456"] {
        assert!(numeric_edit(value), "{value}");
    }
    for value in ["1.2.3", "1-2", "++", "NaN", "12\n3", "12345678901234567"] {
        assert!(!numeric_edit(value), "{value}");
    }
}
#[test]
fn rejects_unrelated_and_oversized_clipboard() {
    assert!(validate_item_text("personal clipboard".into()).is_err());
    assert!(validate_item_text(format!("Rarity: Rare\n--------\n{}", "x".repeat(65536))).is_err());
    assert!(
        validate_item_text(
            "Item Class: Helmets\nRarity: Unique\nGoldrim\nFelt Cap\n--------".into()
        )
        .is_ok()
    );
}

#[test]
fn stale_results_never_replace_new_item() {
    let mut m = EvaluateModel::default();
    let old = m.copy();
    let current = m.copy();
    m.failed(old, "old".into());
    m.searched(old, Results::default());
    assert!(m.copying);
    assert!(m.error.is_none());
    assert!(m.results.is_none());
    assert!(!m.copied(old, "old".into()));
    assert!(m.copied(current, "new".into()));
    m.dismiss();
    m.failed(current, "late".into());
    assert!(!m.visible);
}
#[test]
fn new_copy_cannot_retry_previous_items_text() {
    let mut model = EvaluateModel::default();
    let first = model.copy();
    assert!(model.copied(first, "old item".into()));
    let second = model.copy();
    model.failed(second, "copy failed".into());
    assert!(model.text.is_empty());
    assert!(model.evaluation.is_none());
}
#[test]
fn league_defaults_follow_metadata_without_overwriting_a_valid_choice() {
    let evaluation = Evaluation {
        leagues: vec![
            League {
                id: "Current".into(),
                text: "Current".into(),
            },
            League {
                id: "Hardcore".into(),
                text: "Hardcore".into(),
            },
        ],
        league: "Current".into(),
        ..Evaluation::default()
    };
    for saved in ["", "Expired"] {
        let mut model = EvaluateModel::new(saved.into());
        model.evaluated(0, evaluation.clone());
        assert_eq!(model.league, "Current");
    }
    let mut model = EvaluateModel::new("Hardcore".into());
    model.evaluated(0, evaluation);
    assert_eq!(model.league, "Hardcore");
}

fn observed_character(name: &str, league: Option<&str>) -> retinue_poe2::reader::Snapshot {
    use retinue_poe2::reader::{Identity, Player, Snapshot, Social};
    Snapshot {
        scene: "in_game".into(),
        player: Some(Player {
            name: name.into(),
            class: None,
            level: 10,
            experience: Some(61_693),
            gold: None,
            life: None,
        }),
        social: league.map(|league| Social {
            local: Some(Identity {
                character: name.into(),
                account: "Account".into(),
                league: league.into(),
            }),
            party: vec![],
        }),
        ..Snapshot::default()
    }
}

fn trade_leagues() -> Evaluation {
    Evaluation {
        leagues: ["Standard", "Current", "Hardcore"]
            .into_iter()
            .map(|id| League {
                id: id.into(),
                text: id.into(),
            })
            .collect(),
        league: "Current".into(),
        ..Evaluation::default()
    }
}

#[test]
fn native_league_applies_before_first_search_and_only_once_per_character() {
    let mut model = EvaluateModel::new("Standard".into());
    let session = observed_character("Exile", Some("Current"));
    assert!(!model.observe_session(&session));
    model.evaluated(0, trade_leagues());
    assert_eq!(model.league, "Current");
    model.league = "Hardcore".into();
    assert!(!model.observe_session(&session));
    assert!(!model.observe_session(&observed_character("Exile", None)));
    let copy = model.copy();
    model.copied(copy, "Item".into());
    model.evaluated(copy, trade_leagues());
    assert_eq!(model.league, "Hardcore");
    assert!(model.observe_session(&observed_character("Other", Some("Standard"))));
    assert_eq!(model.league, "Standard");
}

#[test]
fn late_identity_invalidates_old_prices_but_read_failures_do_not() {
    let mut model = EvaluateModel::new("Standard".into());
    model.evaluated(0, trade_leagues());
    let generation = model.generation;
    let prediction = model.prediction_generation;
    assert!(model.observe_session(&observed_character("Exile", Some("Current"))));
    assert_ne!(model.generation, generation);
    model.searched(generation, Results::default());
    model.predicted(
        prediction,
        Some(Estimate {
            amount: 2.0,
            currency: "exalted".into(),
            ..Default::default()
        }),
    );
    assert!(model.results.is_none());
    assert!(model.estimate.is_none());
    let generation = model.generation;
    assert!(!model.observe_session(&retinue_poe2::reader::Snapshot::default()));
    assert!(!model.observe_session(&observed_character("Exile", None)));
    assert_eq!(model.generation, generation);
    assert_eq!(model.league, "Current");
}

#[test]
fn unavailable_leagues_do_not_guess_and_identity_waits_for_trade_metadata() {
    let mut model = EvaluateModel::new("Hardcore".into());
    model.evaluated(0, trade_leagues());
    assert!(!model.observe_session(&observed_character("Solo", Some("SSF Current"))));
    assert_eq!(model.league, "Hardcore");
    assert!(!model.observe_session(&observed_character("New", Some("Future"))));
    let mut evaluation = trade_leagues();
    evaluation.leagues.push(League {
        id: "Future".into(),
        text: "Future".into(),
    });
    model.evaluated(0, evaluation);
    assert_eq!(model.league, "Future");
}

#[test]
fn alt_tab_preserves_pending_results_and_restores_without_focus_theft() {
    let mut model = EvaluateModel::new("Standard".into());
    let id = model.copy();
    model.copied(id, "item".into());
    let mut presentation = Presentation {
        game_active: false,
        keyboard: true,
    };
    assert!(presentation.visible(&model));
    presentation.blur();
    assert!(!presentation.visible(&model));
    model.searched(
        id,
        Results {
            total: 42,
            ..Results::default()
        },
    );
    assert!(!presentation.visible(&model));
    presentation.game_active = true;
    assert!(presentation.visible(&model));
    assert!(!presentation.keyboard);
    assert_eq!(model.results.as_ref().unwrap().total, 42);
    model.dismiss();
    assert!(!presentation.visible(&model));
    presentation.game_active = false;
    presentation.game_active = true;
    assert!(!presentation.visible(&model));
}

#[test]
fn returning_to_game_does_not_reacquire_keyboard_after_layer_blur() {
    let model = EvaluateModel {
        visible: true,
        ..EvaluateModel::default()
    };
    let mut presentation = Presentation {
        game_active: true,
        keyboard: true,
    };
    presentation.blur();
    assert!(presentation.visible(&model));
    assert!(!presentation.keyboard);
    presentation.game_active = false;
    assert!(!presentation.visible(&model));
    presentation.game_active = true;
    assert!(presentation.visible(&model));
    assert!(!presentation.keyboard);
}
#[test]
fn filters_are_explicit_and_reject_invalid_ranges() {
    let mut m = EvaluateModel::new("Standard".into());
    m.evaluated(
        0,
        Evaluation {
            item: Item {
                modifiers: vec![Modifier {
                    id: Some("explicit.life".into()),
                    min: Some(80.0),
                    supported: true,
                    ..Modifier::default()
                }],
                ..Item::default()
            },
            leagues: vec![League {
                id: "Standard".into(),
                text: "Standard".into(),
            }],
            league: "Standard".into(),
            ..Evaluation::default()
        },
    );
    assert_eq!(m.search().unwrap()["filters"], json!([]));
    m.loading = false;
    m.filters[0] = Filter {
        enabled: true,
        min: "90".into(),
        max: "80".into(),
    };
    assert!(m.search().is_err());
    m.filters[0].max = "NaN".into();
    assert!(m.search().is_err());
}
