use super::super::fixture::PanelFixture;
use super::*;
use crate::domain::preferences::Preferences;

fn sample() -> EvaluateModel {
    let data: serde_json::Value = serde_json::from_str(include_str!(
        "../../../../../tests/fixtures/inspect-waystone.json"
    ))
    .unwrap();
    let evaluation: Evaluation = serde_json::from_value(data["evaluation"].clone()).unwrap();
    let mut model = EvaluateModel::new(evaluation.league);
    model.waystone_warnings = serde_json::from_value(data["waystone_warnings"].clone()).unwrap();
    let id = model.begin_copy(ItemAction::Inspect);
    model.copied(id, String::new());
    model.inspected(
        id,
        Inspection {
            item: evaluation.item,
            wiki_url: String::new(),
        },
    );
    model
}

#[test]
fn matches_by_family_counts_compound_once_and_never_clears_incomplete_checks() {
    let model = sample();
    let mut item = model.item().unwrap().clone();
    let mut rules = model.waystone_warnings;
    assert_eq!(
        summary(&item, &rules),
        ("1 warning  /  Incomplete check".into(), ALERT)
    );
    item.modifiers.pop();
    item.modifiers.reverse();
    let damage = item.modifiers.last_mut().unwrap();
    damage.warning_roll = Some(19.);
    assert_eq!(summary(&item, &rules).0, "No matching warnings");
    rules.insert("MapMonsterStunAilmentThreshold".into(), Warning::Any);
    assert_eq!(summary(&item, &rules).0, "1 warning");
    rules.insert(
        "MapMonsterStunAilmentThreshold".into(),
        Warning::Maximum(5.),
    );
    assert!(summary(&item, &rules).0.contains("Incomplete"));
    for status in ["stale", "unavailable", "unknown_base", "unexpected"] {
        item.waystone_catalog = Some(status.into());
        assert!(summary(&item, &rules).0.starts_with("Not checked"));
    }
    item.unidentified = true;
    assert!(summary(&item, &rules).0.contains("hidden"));
}

#[test]
fn thresholds_are_inclusive_persistent_and_cancelable() {
    use WarningAction::*;
    let mut model = sample();
    let mut input = Interaction::default();
    input.menu = Some(Menu::Warning(0));
    assert_eq!(input.warning_limit(&model, 0), Some(20.));
    assert!(!input.change_warning(&mut model, Decrease));
    assert_eq!(input.warning_limit(&model, 0), Some(19.));
    input.close_popup();
    input.menu = Some(Menu::Warning(0));
    assert_eq!(input.warning_limit(&model, 0), Some(20.));
    input.change_warning(&mut model, Increase);
    assert!(input.change_warning(&mut model, Maximum));
    assert!(input.menu.is_none());
    let prefs = Preferences {
        waystone_warnings: model.waystone_warnings.clone(),
        ..Default::default()
    };
    let stored: Preferences = serde_json::from_slice(&serde_json::to_vec(&prefs).unwrap()).unwrap();
    let rule = stored.waystone_warnings["MapMonsterDamageIncrease"];
    assert_eq!(rule.matches(Some(21.)), Some(true));
    assert_eq!(rule.matches(Some(22.)), Some(false));
    input.menu = Some(Menu::Warning(0));
    assert!(input.change_warning(&mut model, Off));
    assert!(model.waystone_warnings.is_empty());
    input.menu = Some(Menu::Warning(2));
    assert!(!input.change_warning(&mut model, Minimum));
    assert!(input.change_warning(&mut model, Any));
    input.menu = Some(Menu::Warning(4));
    assert!(!input.change_warning(&mut model, Any));
}

#[test]
fn roll_ranges_move_to_the_menu_without_removing_effect_text() {
    assert_eq!(
        concise_roll("Players gain 32(35-30)% reduced Flask Charges"),
        "Players gain 32% reduced Flask Charges"
    );
    assert_eq!(
        concise_roll("Adds 2(1-3) to 5(4-6) damage (fire)"),
        "Adds 2 to 5 damage (fire)"
    );
    assert_eq!(concise_roll("-7(-8--6)% (nearby)"), "-7% (nearby)");
    let model = sample();
    assert_eq!(
        warning_details(&model, 0),
        "Tier 1    /    Range: 20-24    /    Warning: At least 20"
    );
    assert_eq!(
        warning_details(&model, 2),
        "Range: 70-79, 70-79    /    Warning: Off"
    );
}

#[test]
fn only_checked_rows_have_controls_and_only_scalar_rows_have_thresholds() {
    let mut panel = PanelFixture::new().unwrap();
    let model = sample();
    for scale in [1., 1.2, 1.25] {
        let frame = Frame {
            size: (1920, 1080),
            scale,
            zoom: scale,
            phase: 0.,
        };
        let mut input = Interaction::default();
        panel.present(frame, &model, &input).unwrap();
        let controls = panel
            .hits
            .iter()
            .filter_map(|h| match h.target {
                Target::Menu(Menu::Warning(i)) => Some(i),
                _ => None,
            })
            .collect::<Vec<_>>();
        assert_eq!(controls, [0, 1, 2]);
        let target = Target::Menu(Menu::Warning(2));
        let rect = panel
            .hits
            .iter()
            .find(|hit| hit.target == target)
            .unwrap()
            .rect;
        assert!(rect.height >= px(40, scale) - 1);
        for y in [rect.y + 1, rect.y + rect.height - 2] {
            assert_eq!(
                panel.hit((rect.x + rect.width / 2) as f64, y as f64),
                Some(target)
            );
        }
        for i in [0, 2] {
            input.menu = Some(Menu::Warning(i));
            panel.present(frame, &model, &input).unwrap();
            let has = |a| panel.hits.iter().any(|h| h.target == Target::Warning(a));
            assert!(has(WarningAction::Off) && has(WarningAction::Any));
            assert_eq!(has(WarningAction::Minimum), i == 0);
            assert_eq!(has(WarningAction::Maximum), i == 0);
        }
    }
}
