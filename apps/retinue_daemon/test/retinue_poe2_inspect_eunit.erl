-module(retinue_poe2_inspect_eunit).
-include_lib("eunit/include/eunit.hrl").

waystone() ->
    <<"Item Class: Waystones\nRarity: Rare\nDesolate Route\nWaystone (Tier 14)\n--------\n"
      "Revives Available: 2 (augmented)\nPack Size: +34% (augmented)\n--------\n"
      "Item Level: 80\n--------\n{ Prefix Modifier \"Painful\" (Tier: 1) }\n"
      "20(20-24)% increased Monster Damage\n{ Suffix Modifier \"of the Unwavering\" (Tier: 2) }\n"
      "Monsters have 71(70-79)% increased Ailment Threshold\nMonsters have 72(70-79)% increased Stun Threshold\n"
      "--------\nAn unfamiliar modifier\n--------\nCan be used in a Map Device, allowing you to enter a Map.">>.

waystone_index() ->
    Base = #{<<"name">> => <<"Waystone (Tier 14)">>, <<"domain">> => <<"area">>,
             <<"tags">> => [<<"map_key_high">>, <<"default">>],
             <<"item_class">> => <<"Map">>},
    Mod = #{<<"name">> => <<"Painful">>, <<"type">> => <<"MapMonsterDamageIncrease">>, <<"domain">> => <<"area">>,
            <<"generation_type">> => <<"prefix">>, <<"required_level">> => 1,
            <<"stats">> => [#{<<"id">> => <<"map_monsters_damage_+%">>}],
            <<"spawn_weights">> => [#{<<"tag">> => <<"map_key_high">>, <<"weight">> => 1}]},
    Pair = Mod#{<<"name">> => <<"of the Unwavering">>, <<"type">> => <<"MapMonsterStunAilmentThreshold">>,
                <<"generation_type">> => <<"suffix">>},
    Other = Mod#{<<"type">> => <<"Other">>,
                 <<"spawn_weights">> => [#{<<"tag">> => <<"tablet">>, <<"weight">> => 1}]},
    {ok, Data} = retinue_poe2_catalog:index(#{<<"bases">> => #{<<"14">> => Base},
        <<"mods">> => #{a => Mod, b => Pair, c => Other, d => Mod#{<<"required_level">> => 10}},
        <<"stats">> => [#{<<"ids">> => [], <<"English">> => []}]}),
    Data#{valid_until => erlang:system_time(second) + 600}.

waystone_coverage_test() ->
    {ok, #{<<"item">> := Item} = Result} = retinue_poe2_inspect:read(waystone()),
    ?assertEqual(<<"unavailable">>, maps:get(<<"waystone_catalog">>, Item)),
    Index = waystone_index(),
    Checked = retinue_poe2_catalog:inspect(Item, Index),
    ?assertMatch(#{<<"waystone_catalog">> := <<"ready">>,
                   <<"properties">> := [#{<<"text">> := <<"Revives Available: ", _/binary>>}, _]}, Checked),
    [Damage, Ailment, Stun, Unknown] = maps:get(<<"modifiers">>, Checked),
    ?assertMatch(#{<<"warning_id">> := <<"MapMonsterDamageIncrease">>, <<"warning_roll">> := 20}, Damage),
    lists:foreach(fun(Row) ->
        ?assertEqual(<<"MapMonsterStunAilmentThreshold">>, maps:get(<<"warning_id">>, Row)),
        ?assertNot(maps:is_key(<<"warning_roll">>, Row))
    end, [Ailment, Stun]),
    ?assertNot(maps:is_key(<<"warning_id">>, Unknown)),
    Wire = Result#{<<"item">> => Checked},
    {ok, Type, Bytes} = poe2_native:encode(<<"inspect_item">>, Wire),
    ?assertEqual({ok, Wire}, poe2_native:decode(Type, Bytes)),
    ?assertMatch(#{<<"waystone_catalog">> := <<"stale">>},
        retinue_poe2_catalog:inspect(Item, Index#{valid_until => 0})),
    ?assertMatch(#{<<"waystone_catalog">> := <<"unknown_base">>},
        retinue_poe2_catalog:inspect(Item#{<<"base">> => <<"Unknown">>}, Index)),
    #{mods := Mods} = Index,
    Key = {name, <<"Painful">>},
    [First | _] = Candidates = maps:get(Key, Mods),
    Updated = Mods#{Key => [First#{<<"type">> => <<"Different">>} | Candidates]},
    #{<<"modifiers">> := [Ambiguous | _]} = retinue_poe2_catalog:inspect(Item, Index#{mods => Updated}),
    ?assertEqual(<<"ambiguous">>, maps:get(<<"resolution">>, Ambiguous)),
    ?assertNot(maps:is_key(<<"warning_id">>, Ambiguous)).

waystone_domain_collision_test() ->
    Text = <<"Item Class: Waystones\nRarity: Rare\nTerror Carving\nWaystone (Tier 15)\n"
             "--------\nItem Level: 82\n--------\n{ Prefix Modifier \"Destructive\" (Tier: 1) }\n"
             "Monsters have 225(200-240)% increased Critical Hit Chance\n"
             "Monsters have +23(21-25)% Critical Damage Bonus\n"
             "{ Suffix Modifier \"of the Prism\" (Tier: 1) }\n+32(30-34)% Monster Elemental Resistances\n"
             "{ Suffix Modifier \"of Shocking\" (Tier: 1) }\nArea has patches of Shocked Ground\n"
             "{ Suffix Modifier \"of Drought\" (Tier: 1) }\nPlayers gain 32(35-30)% reduced Flask Charges">>,
    {ok, Item} = retinue_poe2_trade_item:parse(Text, #{inspect => true}),
    Base = #{<<"name">> => <<"Waystone (Tier 15)">>, <<"item_class">> => <<"Map">>,
             <<"domain">> => <<"area">>, <<"tags">> => [<<"map_key_high">>, <<"map">>, <<"default">>]},
    Mod = fun(Name, Type, Affix, Domain) ->
        Tag = case Domain of <<"area">> -> <<"map_key_high">>; _ -> <<"default">> end,
        #{<<"name">> => Name, <<"type">> => Type, <<"generation_type">> => Affix,
          <<"domain">> => Domain, <<"required_level">> => 1, <<"stats">> => [#{}],
          <<"spawn_weights">> => [#{<<"tag">> => Tag, <<"weight">> => 1}]}
    end,
    Mods = #{
        crit => Mod(<<"Destructive">>, <<"MapMonsterCritIncrease">>, <<"prefix">>, <<"area">>),
        npc => Mod(<<"Destructive">>, <<"AllDamage">>, <<"prefix">>, <<"heist_npc">>),
        resist => Mod(<<"of the Prism">>, <<"MapMonsterElementalResistances">>, <<"suffix">>, <<"area">>),
        ground => Mod(<<"of Shocking">>, <<"MapSpreadShockedGround">>, <<"suffix">>, <<"area">>),
        monster => Mod(<<"of Shocking">>, <<"MonsterModAlwaysShock">>, <<"suffix">>, <<"monster">>),
        flask => Mod(<<"of Drought">>, <<"MapPlayerFlaskChargeGain">>, <<"suffix">>, <<"area">>),
        contract => Mod(<<"of Drought">>, <<"HeistContractPlayersGainReducedFlaskCharges">>, <<"suffix">>, <<"heist_area">>)
    },
    {ok, Index} = retinue_poe2_catalog:index(#{<<"bases">> => #{a => Base}, <<"mods">> => Mods,
                                             <<"stats">> => [#{<<"ids">> => []}]}),
    #{<<"modifiers">> := Rows} = retinue_poe2_catalog:inspect(Item, Index),
    ?assertEqual([{<<"MapMonsterCritIncrease">>, undefined}, {<<"MapMonsterCritIncrease">>, undefined},
                  {<<"MapMonsterElementalResistances">>, 32}, {<<"MapSpreadShockedGround">>, undefined},
                  {<<"MapPlayerFlaskChargeGain">>, 32}],
                 [{maps:get(<<"warning_id">>, M), maps:get(<<"warning_roll">>, M, undefined)} || M <- Rows]).

waystone_refresh_test() ->
    {ok, Item} = retinue_poe2_trade_item:parse(waystone(), #{inspect => true}),
    Index = waystone_index(),
    Parent = self(),
    Loader = fun(Server) ->
        Server ! {catalog_cached, self(), Index#{valid_until => 0}},
        Parent ! {loading, self()},
        receive {finish, Result} -> Result end
    end,
    {ok, Server} = retinue_poe2_catalog:start_link(#{name => undefined, loader => Loader}),
    try
        {loading, Pid} = gen_server:call(Server, {inspect, Item}),
        receive {loading, Pid} -> ok after 1000 -> error(no_loader) end,
        ?assertEqual({loading, Pid}, gen_server:call(Server, {inspect, Item})),
        ?assertMatch(#{<<"waystone_catalog">> := <<"stale">>}, gen_server:call(Server, {cached_inspect, Item})),
        ?assertMatch(#{<<"ranking_status">> := <<"ready">>}, retinue_poe2_catalog:enrich(Server, Item)),
        Ref = monitor(process, Pid),
        Pid ! {finish, {ok, Index, fetched}},
        receive {'DOWN', Ref, process, Pid, _} -> ok after 1000 -> error(loader_timeout) end,
        ?assertMatch(#{<<"waystone_catalog">> := <<"ready">>}, gen_server:call(Server, {inspect, Item})),
        receive {loading, _} -> error(duplicate_loader) after 0 -> ok end
    after gen_server:stop(Server) end.

single_roll_only_test() ->
    Roll = fun(Text) -> maps:get(<<"warning_roll">>,
                        retinue_poe2_trade_item:warning_roll(#{<<"text">> => Text}), undefined) end,
    ?assertEqual(-7, Roll(<<"-7(-8--6)% to all Maximum Resistances">>)),
    ?assertEqual(33, Roll(<<"Players gain 33(35-30)% reduced Flask Charges">>)),
    ?assertEqual(undefined, Roll(<<"Adds 10 to 20 Fire Damage">>)),
    ?assertEqual(undefined, Roll(<<"Monsters are Armoured">>)).

equipment_without_trade_or_catalog_test() ->
    Text = <<"Item Class: Spears\nRarity: Magic\nSharp Iron Spear of Fire\n--------\n"
             "Quality: +5% (augmented)\nPhysical Damage: 10-20 (augmented)\n"
             "Elemental Damage: 1-3, 2-4\nAttacks per Second: 1.50\n--------\n"
             "Requires: Level 12, 20 Dex\n--------\nItem Level: 23\n--------\n"
             "12% increased Physical Damage (rune)\n--------\n"
             "{ Prefix Modifier \"Sharp\" (Tier: 4) }\n+8(7-9) to Dexterity\n"
             "{ Suffix Modifier \"of Fire\" (Tier: 3) }\n+20(18-22)% to Fire Resistance">>,
    {ok, #{<<"item">> := Item, <<"wiki_url">> := Url} = Result} = retinue_poe2_inspect:read(Text),
    ?assertEqual(<<"https://poe2wiki.net/index.php?search=Iron%20Spear">>, Url),
    ?assertEqual(<<"Sharp Iron Spear of Fire">>, maps:get(<<"base">>, Item)),
    Props = [P || #{<<"text">> := P} <- maps:get(<<"properties">>, Item)],
    ?assertMatch([<<"DPS: 30">>, <<"Physical DPS: 22.5">>, <<"Elemental DPS: 7.5">> | _], Props),
    ?assert(lists:member(<<"Requires: Level 12, 20 Dex">>, Props)),
    ?assertMatch([#{<<"section">> := <<"augment">>},
                  #{<<"text">> := <<"+8(7-9) to Dexterity">>, <<"tier_info">> := #{<<"current">> := 4}},
                  #{<<"tier_info">> := #{<<"current">> := 3}}], maps:get(<<"modifiers">>, Item)),
    {ok, Type, Bytes} = poe2_native:encode(<<"inspect_item">>, Result),
    ?assertEqual({ok, Result}, poe2_native:decode(Type, Bytes)).

nontradeable_and_invalid_test() ->
    {ok, #{<<"item">> := Quest}} = retinue_poe2_inspect:read(
        <<"Item Class: Quest Items\nRarity: Quest\nVorana's Logbook\n--------\nQuest item">>),
    ?assertEqual(<<"Quest">>, maps:get(<<"rarity">>, Quest)),
    ?assertEqual({error, invalid_item_text}, retinue_poe2_inspect:read(<<"not an item">>)),
    ?assertEqual({error, invalid_item_text}, retinue_poe2_inspect:read(undefined)).

unique_wiki_and_missing_speed_test() ->
    {ok, #{<<"item">> := Item, <<"wiki_url">> := Url}} = retinue_poe2_inspect:read(
        <<"Item Class: Spears\nRarity: Unique\nA & B\nIron Spear\n--------\nPhysical Damage: 1-4\n--------\nItem Level: 5">>),
    ?assertEqual(<<"https://poe2wiki.net/index.php?search=A%20%26%20B">>, Url),
    ?assertEqual([#{<<"text">> => <<"Physical Damage: 1-4">>}], maps:get(<<"properties">>, Item)).
