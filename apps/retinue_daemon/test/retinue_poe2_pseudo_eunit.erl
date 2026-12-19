-module(retinue_poe2_pseudo_eunit).
-include_lib("eunit/include/eunit.hrl").

-define(LIFE, <<"pseudo.pseudo_total_life">>).
-define(ATTR, <<"pseudo.pseudo_total_attributes">>).
-define(STR, <<"pseudo.pseudo_total_strength">>).
-define(RES, <<"pseudo.pseudo_total_elemental_resistance">>).
-define(FIRE, <<"pseudo.pseudo_total_fire_resistance">>).
-define(CHAOS, <<"pseudo.pseudo_total_chaos_resistance">>).
-define(UNREVEALED_P, <<"pseudo.pseudo_number_of_unrevealed_prefix_mods">>).
-define(UNREVEALED_S, <<"pseudo.pseudo_number_of_unrevealed_suffix_mods">>).
-define(UNREVEALED, <<"pseudo.pseudo_number_of_unrevealed_mods">>).

unrevealed_slot_is_occupied_and_searchable_test() ->
    Item = prepare(<<"{ Prefix Modifier \"Healthy\" (Tier: 2) }\n+80 to maximum Life\n"
                     "--------\nDesecrated Prefix\n">>),
    ?assertMatch(#{<<"text">> := <<"1 Unrevealed Prefix Modifier">>, <<"min">> := 1,
                   <<"hidden">> := false}, row(?UNREVEALED_P, Item)),
    ?assertEqual(undefined, row(?UNREVEALED, Item)),
    ?assertEqual(undefined, row(?UNREVEALED_S, Item)),
    ?assertMatch(#{<<"min">> := 1}, row(<<"pseudo.pseudo_number_of_empty_prefix_mods">>, Item)),
    ?assertMatch(#{<<"min">> := 3}, row(<<"pseudo.pseudo_number_of_empty_suffix_mods">>, Item)),
    ?assertEqual(undefined, row(null, Item)),
    {ok, Bytes} = file:read_file(retinue_test:fixture("poe2_trade_filters.json")),
    {ok, Options} = retinue_poe2_trade_query:options(json:decode(Bytes)),
    Request = #{<<"league">> => <<"Standard">>,
                <<"filters">> => [#{<<"id">> => ?UNREVEALED_P, <<"min">> => 1}]},
    ?assertMatch({ok, #{<<"query">> := #{<<"stats">> := [#{<<"filters">> :=
        [#{<<"id">> := ?UNREVEALED_P, <<"value">> := #{<<"min">> := 1}}]}]}}},
        retinue_poe2_trade_query:build(Request, Item, [#{<<"id">> => <<"Standard">>}], Options)).

unrevealed_mixed_slots_keep_individual_filters_test() ->
    Item = prepare(<<"{ Suffix Modifier \"Strong\" (Tier: 2) }\n+10 to Strength\n"
                     "Desecrated Prefix\nDesecrated Suffix (desecrated)\nDesecrated Prefix">>),
    ?assertMatch(#{<<"hidden">> := true, <<"min">> := 2}, row(?UNREVEALED_P, Item)),
    ?assertMatch(#{<<"hidden">> := true, <<"min">> := 1}, row(?UNREVEALED_S, Item)),
    ?assertMatch(#{<<"hidden">> := false, <<"min">> := 3}, row(?UNREVEALED, Item)),
    ?assertMatch(#{<<"min">> := 1}, row(<<"pseudo.pseudo_number_of_empty_suffix_mods">>, Item)),
    ?assertMatch(#{<<"min">> := 1}, row(<<"pseudo.pseudo_number_of_empty_prefix_mods">>, Item)),
    ?assertMatch(#{<<"min">> := 1}, row(?UNREVEALED_S, prepare(<<"Desecrated Suffix">>))),
    Revealed = prepare(<<"{ Desecrated Prefix Modifier \"Healthy\" (Tier: 2) }\n"
                         "+80 to maximum Life\n--------\nNote: Desecrated Prefix">>),
    ?assertEqual(undefined, row(?UNREVEALED_P, Revealed)).

unrevealed_slots_use_only_available_catalog_filters_test() ->
    {ok, Item} = retinue_poe2_trade_item:parse(
        <<"Item Class: Rings\nRarity: Rare\nLoop\nGold Ring\n--------\nItem Level: 80\n"
          "--------\nDesecrated Prefix\nDesecrated Suffix">>, #{}),
    ?assertEqual({[], #{}}, retinue_poe2_pseudo:derive(Item, #{})),
    ?assertMatch([#{<<"text">> := <<"Desecrated Prefix">>},
                  #{<<"text">> := <<"Desecrated Suffix">>}], maps:get(<<"modifiers">>, Item)),
    {Filters, Replaced} = retinue_poe2_pseudo:derive(Item, #{?UNREVEALED_S => <<"# Unrevealed Suffix Modifiers">>}),
    ?assertMatch([#{<<"id">> := ?UNREVEALED_S, <<"hidden">> := false}], Filters),
    ?assertEqual(1, map_size(Replaced)),
    Partial = retinue_poe2_trade_profiles:prepare(Item#{
        pseudo_labels => #{?UNREVEALED_S => <<"# Unrevealed Suffix Modifiers">>}}),
    ?assertMatch(#{<<"text">> := <<"Desecrated Prefix">>}, row(null, Partial)).

aggregate_query_test() ->
    Item = prepare(<<
        "{ Prefix Modifier \"Healthy\" (Tier: 2) ", 16#2014/utf8, " Life }\n",
        "+80(70-90) to maximum Life\n",
        "{ Suffix Modifier \"Strong\" (Tier: 2) }\n",
        "+10(8-12) to Strength\n",
        "{ Suffix Modifier \"Talented\" (Tier: 2) }\n",
        "+5(4-6) to all Attributes\n">>),
    ?assertNot(maps:is_key(pseudo_labels, Item)),
    ?assertMatch(#{<<"text">> := <<"+110 total maximum Life">>,
                   <<"magnitudes">> := [#{<<"min">> := 94, <<"max">> := 126}],
                   <<"quick_selected">> := true, <<"exact_selected">> := true,
                   <<"ranges">> := #{<<"fuzzy">> := #{<<"min">> := 99}}}, row(?LIFE, Item)),
    ?assertMatch(#{<<"min">> := 25}, row(?ATTR, Item)),
    ?assertMatch(#{<<"min">> := 15, <<"hidden">> := true}, row(?STR, Item)),
    ?assertMatch(#{<<"hidden">> := true, <<"merged_into">> := [?LIFE],
                   <<"quick_selected">> := false, <<"exact_selected">> := false},
                 row(<<"explicit.life">>, Item)),
    ?assertMatch(#{<<"min">> := 2, <<"quick_selected">> := false},
                 row(<<"pseudo.pseudo_number_of_empty_prefix_mods">>, Item)),
    ?assertMatch(#{<<"min">> := 1, <<"text">> := <<"1 Empty Suffix Modifier">>},
                 row(<<"pseudo.pseudo_number_of_empty_suffix_mods">>, Item)),
    {ok, Bytes} = file:read_file(retinue_test:fixture("poe2_trade_filters.json")),
    {ok, Options} = retinue_poe2_trade_query:options(json:decode(Bytes)),
    lists:foreach(fun(Id) ->
        Request = #{<<"league">> => <<"Standard">>, <<"filters">> => [#{<<"id">> => Id, <<"min">> => 75}]},
        ?assertMatch({ok, #{<<"query">> := #{<<"stats">> := [#{<<"filters">> :=
            [#{<<"id">> := Id, <<"value">> := #{<<"min">> := 75}}]}]}}},
            retinue_poe2_trade_query:build(Request, Item, [#{<<"id">> => <<"Standard">>}], Options))
    end, [?LIFE, <<"explicit.life">>]).

custom_profiles_test() ->
    Item = prepare(<<"{ Prefix Modifier \"Healthy\" (Tier: 2) ", 16#2014/utf8, " Life }\n",
                     "+80(70-90) to maximum Life">>),
    Recipe = #{<<"id">> => 1, <<"lower">> => -15, <<"upper">> => 10, <<"sections">> => [<<"explicit">>]},
    Ranked = Recipe#{<<"id">> => 2, <<"sections">> => [<<"pseudo">>]},
    ?assert(retinue_poe2_trade_profiles:valid_recipes([Recipe, Ranked])),
    ?assertNot(retinue_poe2_trade_profiles:valid_recipes([Recipe, Recipe])),
    lists:foreach(fun(Bad) ->
        ?assertNot(retinue_poe2_trade_profiles:valid_recipes([maps:merge(Recipe, Bad)]))
    end, [#{<<"id">> => 0}, #{<<"lower">> => 11}, #{<<"upper">> => 51},
          #{<<"sections">> => [<<"other">>]}, #{<<"sections">> => [<<"implicit">>, <<"implicit">>]}]),
    #{<<"profile_category">> := <<"nonunique">>, <<"modifiers">> := Rows,
      <<"custom_profiles">> := [#{<<"rows">> := Raw}, #{<<"rows">> := Totals}]} =
        retinue_poe2_trade_profiles:configure(Item, [Recipe, Ranked]),
    Enabled = fun(Picks) -> [{Id, Bounds} || {#{<<"id">> := Id},
        #{<<"enabled">> := true, <<"bounds">> := Bounds}} <- lists:zip(Rows, Picks)] end,
    Expected = #{<<"min">> => 68, <<"max">> => 88},
    ?assertEqual([{<<"explicit.life">>, Expected}], Enabled(Raw)),
    ?assertEqual([{?LIFE, Expected}], Enabled(Totals)).

custom_bounds_test() ->
    Row = #{<<"supported">> => true, <<"section">> => <<"explicit">>, <<"min">> => 40,
            <<"id">> => <<"explicit.stat_2448633171">>},
    Fixed = Row#{<<"id">> => <<"explicit.life">>, <<"magnitudes">> => [#{<<"min">> => 40, <<"max">> => 40}]},
    Property = Row#{<<"section">> => <<"property">>, <<"id">> => <<"property.gem_level">>, <<"min">> => 17},
    Item = #{<<"profile_category">> => <<"unique">>, <<"modifiers">> => [Row, Fixed, Property]},
    Recipe = #{<<"id">> => 1, <<"lower">> => -15, <<"upper">> => 50, <<"sections">> => []},
    #{<<"custom_profiles">> := [#{<<"rows">> := Results}]} =
        retinue_poe2_trade_profiles:configure(Item, [Recipe]),
    ?assertEqual([#{<<"max">> => 46}, #{<<"min">> => 40}, #{<<"min">> => 14}],
        [B || #{<<"bounds">> := B} <- Results]).

subtotal_gates_test() ->
    All = prepare(<<"+5 to all Attributes">>),
    ?assertMatch(#{<<"min">> := 15}, row(?ATTR, All)),
    ?assertEqual(undefined, row(?STR, All)),
    ?assertEqual(undefined, row(?LIFE, All)),
    ?assertEqual(undefined, row(<<"pseudo.pseudo_number_of_empty_prefix_mods">>, All)),
    Base = prepare(<<"+18 to maximum Life">>),
    ?assertMatch(#{<<"min">> := 18}, row(?LIFE, Base)),
    ?assertMatch(#{<<"min">> := 14}, row(?ATTR, prepare(<<"+7 to Strength and Dexterity">>))).

resistances_and_hybrids_test() ->
    Item = prepare(<<"{ Suffix Modifier \"Prismatic\" (Tier: 1) }\n",
                     "+10% to all Elemental Resistances\n+7% to Fire and Chaos Resistances\n",
                     "{ Suffix Modifier \"Hot\" (Tier: 2) }\n-3% to Fire Resistance">>),
    ?assertMatch(#{<<"min">> := 34}, row(?RES, Item)),
    ?assertMatch(#{<<"min">> := 7}, row(?CHAOS, Item)),
    ?assertMatch(#{<<"min">> := 14, <<"hidden">> := true}, row(?FIRE, Item)),
    ?assertMatch(#{<<"merged_into">> := [?RES, ?CHAOS]}, row(<<"explicit.hybrid">>, Item)),
    ?assertMatch(#{<<"min">> := 2, <<"hidden">> := true}, row(<<"pseudo.pseudo_number_of_affix_mods">>, Item)),
    ?assertMatch(#{<<"text">> := <<"-5% total Elemental Resistance">>},
                 row(?RES, prepare(<<"-5% to Fire Resistance">>))).

unsupported_sources_stay_visible_test() ->
    Item = prepare(<<"+12 to maximum Life\n+8 to maximum Life\n+6 to maximum Life (fractured)">>),
    ?assertMatch(#{<<"min">> := 20}, row(?LIFE, Item)),
    ?assertMatch(#{<<"min">> := 20, <<"hidden">> := true}, row(<<"explicit.life">>, Item)),
    ?assertMatch(#{<<"exact_selected">> := true}, row(<<"fractured.life">>, Item)),
    NoMatch = prepare(<<"+80(1-5) to maximum Life">>),
    ?assertEqual(undefined, row(?LIFE, NoMatch)),
    ?assertMatch(#{<<"exact_selected">> := true}, row(<<"explicit.life">>, NoMatch)),
    Stat = #{id => ?LIFE, label => <<"# total maximum Life">>, count => 1, selectable => true},
    ?assertEqual(#{}, retinue_poe2_pseudo:labels(#{pseudo => [Stat, Stat]})),
    ?assertEqual(#{}, retinue_poe2_pseudo:labels(#{pseudo => [Stat#{selectable => false}]})).

map_profile_selection_test() ->
    Text = <<"{ Suffix Modifier \"Hot\" (Tier: 2) }\n+3% to Fire Resistance">>,
    Count = <<"pseudo.pseudo_number_of_affix_mods">>,
    Waystone = prepare(<<"Waystones">>, Text),
    ?assertMatch(#{<<"quick_selected">> := true, <<"hidden">> := true}, row(Count, Waystone)),
    Tablet = prepare(<<"Tablets">>, Text),
    ?assertMatch(#{<<"quick_selected">> := true}, row(<<"explicit.fire">>, Tablet)),
    ?assertMatch(#{<<"quick_selected">> := false}, row(Count, Tablet)).

identity_fallback_test() ->
    Life = [<<"base_maximum_life">>],
    Known = #{<<"ids">> => Life, <<"English">> => []},
    Direct = #{<<"ids">> => [<<"other">>], <<"trade_stats">> => [#{<<"id">> => <<"explicit.a">>}]},
    Row = #{<<"id">> => <<"explicit.a">>, <<"display_template">> => <<"# to maximum Life">>},
    Resolve = fun(R, Stats) ->
        retinue_poe2_stat_identity:resolve(R, retinue_poe2_stat_identity:index(Stats))
    end,
    ?assertEqual(Life, Resolve(Row, [Known])),
    ?assertEqual([], Resolve(Row, [])),
    ?assertEqual([<<"other">>], Resolve(Row, [Known, Direct])),
    ?assertEqual([], Resolve(Row, [Known, Direct, Direct#{<<"ids">> => Life}])),
    Both = Row#{<<"id">> => <<"explicit.a,explicit.b">>},
    ?assertEqual([], Resolve(Both, [Known, Direct])),
    ?assertEqual(Life, Resolve(Both, [Known])),
    ?assertEqual([], Resolve(Row#{<<"display_template">> => <<"Minions have # to maximum Life">>}, [Known])).

row(Id, Item) ->
    case [R || #{<<"id">> := Key} = R <- maps:get(<<"modifiers">>, Item), Key =:= Id] of
        [Row] -> Row;
        [] -> undefined
    end.

prepare(Mods) -> prepare(<<"Rings">>, Mods).

prepare(Class, Mods) ->
    Source = [{<<"explicit.life">>, <<"# to maximum Life">>, <<"base_maximum_life">>},
              {<<"explicit.str">>, <<"# to Strength">>, <<"additional_strength">>},
              {<<"explicit.dual">>, <<"# to Strength and Dexterity">>, <<"additional_strength_and_dexterity">>},
              {<<"explicit.all">>, <<"# to all Attributes">>, <<"additional_all_attributes">>},
              {<<"explicit.ele">>, <<"#% to all Elemental Resistances">>, <<"base_resist_all_elements_%">>},
              {<<"explicit.hybrid">>, <<"#% to Fire and Chaos Resistances">>, <<"fire_and_chaos_damage_resistance_%">>},
              {<<"explicit.fire">>, <<"#% to Fire Resistance">>, <<"base_fire_damage_resistance_%">>}],
    Pseudo = [{?LIFE, <<"+# total maximum Life">>}, {?STR, <<"+# total to Strength">>},
              {?ATTR, <<"+# total to Attributes">>}, {?RES, <<"+#% total Elemental Resistance">>},
              {?CHAOS, <<"+#% total to Chaos Resistance">>}, {?FIRE, <<"+#% total to Fire Resistance">>},
              {<<"pseudo.pseudo_number_of_empty_prefix_mods">>, <<"# Empty Prefix Modifiers">>},
              {<<"pseudo.pseudo_number_of_empty_suffix_mods">>, <<"# Empty Suffix Modifiers">>},
              {<<"pseudo.pseudo_number_of_affix_mods">>, <<"# Modifiers">>},
              {?UNREVEALED_P, <<"# Unrevealed Prefix Modifiers">>},
              {?UNREVEALED_S, <<"# Unrevealed Suffix Modifiers">>},
              {?UNREVEALED, <<"# Unrevealed Modifiers">>}],
    {ok, Catalog} = retinue_poe2_trade_item:catalog(#{<<"result">> => [
        #{<<"id">> => <<"explicit">>, <<"entries">> => [#{<<"id">> => Id, <<"text">> => T} || {Id,T,_} <- Source]},
        #{<<"id">> => <<"fractured">>, <<"entries">> => [
            #{<<"id">> => <<"fractured.life">>, <<"text">> => <<"# to maximum Life">>}]},
        #{<<"id">> => <<"pseudo">>, <<"entries">> => [#{<<"id">> => Id, <<"text">> => T} || {Id,T} <- Pseudo]}]}),
    Text = <<"Item Class: ", Class/binary, "\nRarity: Rare\nTest Loop\nGold Ring\n--------\nItem Level: 82\n--------\n", Mods/binary>>,
    {ok, Item} = retinue_poe2_trade_item:parse(Text, Catalog),
    {ok, Index} = retinue_poe2_catalog:index(#{<<"bases">> => #{<<"ring">> => #{<<"name">> => <<"Gold Ring">>}},
        <<"mods">> => #{<<"unused">> => #{}},
        <<"stats">> => [#{<<"ids">> => [Stat], <<"English">> => []} || {_, _, Stat} <- Source]}),
    retinue_poe2_catalog:annotate(Item#{pseudo_labels => retinue_poe2_pseudo:labels(Catalog)}, Index).
