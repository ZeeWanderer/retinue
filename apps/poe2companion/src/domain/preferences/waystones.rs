use super::{Warning, Warnings};

// Display labels and a starting selection, not a second affix resolver.
// The daemon alone identifies which family a particular Waystone rolled.
pub(crate) const SUGGESTED: &[(&str, &str)] = &[
    (
        "MapPlayerMaximumResists",
        "Lower maximum player resistances",
    ),
    (
        "MapMonsterCritIncrease",
        "Monster critical chance and damage",
    ),
    ("MapMonsterDamageAsChaos", "Extra chaos damage"),
    ("MapMonsterDamageAsCold", "Extra cold damage"),
    ("MapMonsterDamageAsFire", "Extra fire damage"),
    ("MapMonsterDamageAsLightning", "Extra lightning damage"),
    (
        "MapMonstersElementalPenetration",
        "Elemental resistance penetration",
    ),
];

pub(crate) const GROUPS: &[(&str, &[(&str, &str)])] = &[
    ("Suggested", SUGGESTED),
    (
        "Offence",
        &[
            ("MapMonsterDamageIncrease", "Monster damage"),
            (
                "MapMonsterSpeedIncrease",
                "Monster attack, cast and movement speed",
            ),
            ("MapMonsterAccuracy", "Monster accuracy"),
            ("MapMonsterArmourBreak", "Armour break"),
            ("MapMonsterBleeding", "Bleeding"),
            ("MapMonsterPoisoning", "Poison"),
            ("MapMonsterElementAilmentChance", "Elemental ailment chance"),
            ("MapMonsterStunBuildup", "Stun buildup"),
        ],
    ),
    (
        "Defence",
        &[
            ("MapMonsterLifeIncrease", "Monster life"),
            ("MapMonsterArmoured", "Monster armour"),
            ("MapMonsterEnergyShield", "Monster energy shield"),
            ("MapMonsterEvasive", "Monster evasion"),
            (
                "MapMonsterElementalResistances",
                "Monster elemental resistances",
            ),
            (
                "MapMonsterStunAilmentThreshold",
                "Monster stun and ailment thresholds",
            ),
            (
                "MapMonstersBaseSelfCriticalMultiplier",
                "Reduced critical damage taken",
            ),
            ("MapMonstersCurseEffectOnSelf", "Reduced effect of curses"),
        ],
    ),
    (
        "Hazards",
        &[
            ("MapPlayerCooldownRecovery", "Slower cooldown recovery"),
            ("MapPlayerFlaskChargeGain", "Reduced flask charges gained"),
            (
                "MapPlayerRecoveryRate",
                "Slower life and energy shield recovery",
            ),
            ("MapPlayerElementalWeakness", "Elemental Weakness zones"),
            ("MapPlayerEnfeeble", "Enfeeble zones"),
            ("MapPlayerTemporalChains", "Temporal Chains zones"),
            ("MapSpreadBurningGround", "Burning ground"),
            ("MapSpreadChilledGround", "Chilled ground"),
            ("MapSpreadShockedGround", "Shocked ground"),
        ],
    ),
];

pub(super) fn defaults() -> Warnings {
    SUGGESTED
        .iter()
        .map(|&(id, _)| (id.to_owned(), Warning::Any))
        .collect()
}
