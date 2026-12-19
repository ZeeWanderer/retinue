-module(retinue_poe2_stat_identity).
-export([index/1, resolve/2]).

%% RePoE's 1.0 descriptions can have ids but neither translations nor
%% trade_stats. In that case use the exact template already matched by the
%% official English trade parser, only for known, present ID signatures.
index(Stats) ->
    Templates = templates(),
    lists:foldl(fun(#{<<"ids">> := Ids} = Stat, Acc) ->
        Direct = lists:foldl(fun(#{<<"id">> := Id}, A) -> add(Id, Ids, A) end,
                             Acc, maps:get(<<"trade_stats">>, Stat, [])),
        case maps:find(Ids, Templates) of
            {ok, Template} -> add({template, Template}, Ids, Direct);
            error -> Direct
        end
    end, #{}, Stats).

add(Key, Ids, Index) ->
    Index#{Key => lists:usort([Ids | maps:get(Key, Index, [])])}.

resolve(#{<<"id">> := Id} = Row, Index) ->
    Matches = [maps:get(K, Index, []) || K <- binary:split(Id, <<",">>, [global])],
    case lists:usort(Matches) of
        [[Known = [_ | _]]] -> Known;
        [[]] ->
            case maps:get({template, maps:get(<<"display_template">>, Row, undefined)}, Index, []) of
                [Only] -> Only;
                _ -> []
            end;
        _ -> []
    end.

templates() ->
    #{
        [<<"additional_strength">>] => <<"# to Strength">>,
        [<<"additional_dexterity">>] => <<"# to Dexterity">>,
        [<<"additional_intelligence">>] => <<"# to Intelligence">>,
        [<<"additional_strength_and_dexterity">>] => <<"# to Strength and Dexterity">>,
        [<<"additional_strength_and_intelligence">>] => <<"# to Strength and Intelligence">>,
        [<<"additional_dexterity_and_intelligence">>] => <<"# to Dexterity and Intelligence">>,
        [<<"additional_all_attributes">>] => <<"# to all Attributes">>,
        [<<"base_maximum_life">>] => <<"# to maximum Life">>,
        [<<"base_maximum_mana">>] => <<"# to maximum Mana">>,
        [<<"base_fire_damage_resistance_%">>] => <<"#% to Fire Resistance">>,
        [<<"base_cold_damage_resistance_%">>] => <<"#% to Cold Resistance">>,
        [<<"base_lightning_damage_resistance_%">>] => <<"#% to Lightning Resistance">>,
        [<<"base_chaos_damage_resistance_%">>] => <<"#% to Chaos Resistance">>,
        [<<"base_resist_all_elements_%">>] => <<"#% to all Elemental Resistances">>,
        [<<"fire_and_chaos_damage_resistance_%">>] => <<"#% to Fire and Chaos Resistances">>,
        [<<"cold_and_chaos_damage_resistance_%">>] => <<"#% to Cold and Chaos Resistances">>,
        [<<"lightning_and_chaos_damage_resistance_%">>] => <<"#% to Lightning and Chaos Resistances">>,
        [<<"base_movement_velocity_+%">>] => <<"#% increased Movement Speed">>,
        [<<"local_maximum_prefixes_allowed_+">>] => <<"# Prefix Modifier allowed">>,
        [<<"local_maximum_suffixes_allowed_+">>] => <<"# Suffix Modifier allowed">>,
        [<<"local_attack_speed_+%">>] => <<"#% increased Attack Speed">>,
        [<<"local_critical_strike_chance">>] => <<"#% to Critical Hit Chance">>,
        [<<"local_minimum_added_physical_damage">>, <<"local_maximum_added_physical_damage">>] =>
            <<"Adds # to # Physical Damage">>,
        [<<"local_physical_damage_+%">>, <<"local_weapon_no_physical_damage">>] =>
            <<"#% increased Physical Damage">>,
        [<<"local_minimum_added_fire_damage">>, <<"local_maximum_added_fire_damage">>] =>
            <<"Adds # to # Fire Damage">>,
        [<<"local_minimum_added_cold_damage">>, <<"local_maximum_added_cold_damage">>] =>
            <<"Adds # to # Cold Damage">>,
        [<<"local_minimum_added_lightning_damage">>, <<"local_maximum_added_lightning_damage">>] =>
            <<"Adds # to # Lightning Damage">>,
        [<<"local_base_physical_damage_reduction_rating">>] => <<"# to Armour">>,
        [<<"local_physical_damage_reduction_rating_+%">>] => <<"#% increased Armour">>,
        [<<"local_base_evasion_rating">>] => <<"# to Evasion Rating">>,
        [<<"local_evasion_rating_+%">>] => <<"#% increased Evasion Rating">>,
        [<<"local_energy_shield">>] => <<"# to maximum Energy Shield">>,
        [<<"local_energy_shield_+%">>] => <<"#% increased Energy Shield">>,
        [<<"local_armour_and_evasion_+%">>] => <<"#% increased Armour and Evasion">>,
        [<<"local_armour_and_energy_shield_+%">>] => <<"#% increased Armour and Energy Shield">>,
        [<<"local_evasion_and_energy_shield_+%">>] => <<"#% increased Evasion and Energy Shield">>,
        [<<"base_maximum_ward">>] => <<"# to maximum Runic Ward">>,
        [<<"local_ward_+%">>] => <<"#% increased Runic Ward">>,
        [<<"local_spirit">>] => <<"# to Spirit">>,
        [<<"local_spirit_+%">>] => <<"#% increased Spirit">>,
        [<<"base_item_found_rarity_+%">>] => <<"#% increased Rarity of Items found">>,
        [<<"melee_skill_gem_level_+">>] => <<"# to Level of all Melee Skills">>,
        [<<"projectile_skill_gem_level_+">>] => <<"# to Level of all Projectile Skills">>,
        [<<"trap_skill_gem_level_+">>] => <<"# to Level of all Trap Skills">>,
        [<<"local_maximum_quality_is_%">>] => <<"Maximum Quality is #%">>,
        [<<"base_life_regeneration_rate_per_minute">>] => <<"# Life Regeneration per second">>
    }.
