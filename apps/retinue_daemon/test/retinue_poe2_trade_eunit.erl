-module(retinue_poe2_trade_eunit).
-include_lib("eunit/include/eunit.hrl").
-export([fixture/0, item/0, http/4]).

listing_rates_test() ->
    Now = 700000000,
    Times = {Now - 1, Now, 0, Now + 1},
    Ex = <<"exalted">>, Div = <<"divine">>, Chaos = <<"chaos">>, Regal = <<"regal">>,
    Market = #{Div => #{Ex => [[1, 50, 4], [0, 99, 2], [3, 200, 5]]},
               Chaos => #{Ex => [[1, 5, 10]], Div => [[1, 0.2, 10]]},
               Regal => #{Ex => [[2, 2, 1]], Div => [[1, 0.25, 10]]},
               <<"none">> => #{Ex => [[1, 0, 2], [0, 1, 0], [9, 1, 2]]}},
    Currencies = [Chaos, Ex, Div, Regal, <<"none">>],
    Get = fun(Source, Ids) ->
        retinue_poe2_prices:rates({Times, Market, Source}, <<"Test">>, Ids, Now)
    end,
    ?assertEqual([#{<<"currency">> => C, <<"factor">> => F} ||
                     {C,F} <- [{Chaos,1.0},{Ex,0.2},{Div,10.0},{Regal,2.5}]],
                 Get(undefined, Currencies)),
    ?assertEqual(Get(undefined, Currencies), Get(<<"Test">>, Currencies)),
    ?assertEqual([], Get(<<"Standard">>, Currencies)),
    ?assertEqual([], Get(null, [<<"unavailable">>, Ex])),
    ?assertEqual([], retinue_poe2_prices:rates(undefined, <<"Test">>, Currencies, Now)).

parser_test() ->
    {ok, Item} = parse(item()),
    ?assertMatch(#{<<"name">> := <<"Doom Shelter">>, <<"base">> := <<"Felt Cap">>,
                   <<"rarity">> := <<"Rare">>, <<"item_level">> := 77,
                   <<"corrupted">> := true, <<"unidentified">> := false}, Item),
    [Life, Range, Negative, Unknown, Ambiguous, Implicit, Augment, Bonded] = maps:get(<<"modifiers">>, Item),
    ?assertMatch(#{<<"id">> := <<"explicit.stat_3299347043">>, <<"min">> := 82, <<"max">> := 82}, Life),
    ?assertMatch(#{<<"id">> := <<"explicit.stat_1940865751">>, <<"min">> := 15.0, <<"max">> := 15.0}, Range),
    ?assertMatch(#{<<"min">> := -12.5}, Negative),
    ?assertMatch(#{<<"supported">> := false, <<"id">> := null}, Unknown),
    ?assertMatch(#{<<"supported">> := true,
        <<"id">> := <<"explicit.stat_2144192055,explicit.stat_53045048">>}, Ambiguous),
    ?assertMatch(#{<<"id">> := <<"implicit.stat_3299347043">>, <<"section">> := <<"implicit">>}, Implicit),
    ?assertMatch(#{<<"id">> := <<"rune.stat_3299347043">>, <<"section">> := <<"augment">>}, Augment),
    ?assertMatch(#{<<"id">> := <<"rune.stat_2280525771">>, <<"min">> := 25}, Bonded),
    ?assertEqual({ok, Item}, parse(item())).

profile_ranges_test_() ->
    {ok, Bytes} = file:read_file(retinue_test:fixture("poe2_trade_profiles.json")),
    [{binary_to_list(Name), ?_assertEqual(Expected,
        retinue_poe2_trade_profiles:ranges(Modifier#{<<"supported">> => true}))}
     || #{<<"name">> := Name, <<"modifier">> := Modifier, <<"expected">> := Expected}
         <- json:decode(Bytes)].

original_parser_cases_test_() ->
    #{<<"cases">> := Cases} = read_fixture("poe2_modifier_cases.json"),
    [{binary_to_list(maps:get(<<"name">>, Case)), fun() -> original_parser_case(Case) end} || Case <- Cases].

original_parser_case(Case) ->
    Name = maps:get(<<"name">>, Case),
    {ok, Text} = file:read_file(filename:join([retinue_test:fixtures(), "poe2_" ++ binary_to_list(Name) ++ ".txt"])),
    Http = fun
        (get, <<"/api/trade2/data/stats">>, _, _) ->
            {ok, 200, #{}, iolist_to_binary(json:encode(read_fixture("poe2_modifier_stats.json")))};
        (get, <<"/api/trade2/data/items">>, _, _) ->
            {ok, 200, #{}, <<"{\"result\":[{\"entries\":[{\"type\":\"Stone Charm\"}]}]}">>};
        (Method, Path, Headers, Body) -> http(Method, Path, Headers, Body)
    end,
    with_service(fun(Server, _, _) ->
        {ok, #{<<"item">> := Item}} = retinue_poe2_trade:request(Server,
            #{<<"op">> => <<"trade_item">>, <<"text">> => Text}),
        ?assertNot(maps:is_key(<<"custom_profiles">>, Item)),
        Recipe = #{<<"id">> => 4, <<"lower">> => -10, <<"upper">> => 50, <<"sections">> => [<<"explicit">>]},
        {ok, #{<<"item">> := Profiled}} = retinue_poe2_trade:request(Server,
            #{<<"op">> => <<"trade_item">>, <<"text">> => Text, <<"recipes">> => [Recipe]}),
        [#{<<"id">> := 4, <<"rows">> := Projected}] = maps:get(<<"custom_profiles">>, Profiled),
        ?assertEqual(length(maps:get(<<"modifiers">>, Item)), length(Projected)),
        ?assertEqual(Item, maps:remove(<<"custom_profiles">>, Profiled)),
        ?assertEqual(maps:get(<<"base">>, Case), maps:get(<<"base">>, Item)),
        ?assertEqual(maps:get(<<"category">>, Case), maps:get(<<"category">>, Item)),
        Rows = [R || R <- maps:get(<<"modifiers">>, Item), maps:get(<<"section">>, R) =/= <<"property">>],
        ?assert(lists:all(fun(R) -> maps:get(<<"supported">>, R) end, Rows)),
        maps:foreach(fun(Section, Hashes) ->
            Target = case Section of <<"rune">> -> <<"augment">>; _ -> Section end,
            ?assertEqual([Id || [Id, _] <- Hashes],
                [maps:get(<<"id">>, R) || R <- Rows, maps:get(<<"section">>, R) =:= Target])
        end, maps:get(<<"hashes">>, Case)),
        Filters = [maps:merge(#{<<"id">> => maps:get(<<"id">>, R)},
            maps:get(<<"allmods">>, maps:get(<<"ranges">>, R))) || R <- Rows],
        {ok, #{<<"query">> := Query}} = build((search_request())#{<<"filters">> => Filters}, Item, leagues()),
        Stats = [G#{<<"filters">> => [maps:remove(<<"disabled">>, F) || F <- maps:get(<<"filters">>, G)]}
                 || G <- maps:get(<<"stats">>, Query)],
        ?assertEqual(maps:get(<<"stats">>, Case), Stats),
        ?assertEqual(maps:get(<<"rarity">>, Item) =/= <<"Rare">>, maps:get(<<"auto_search">>, Item))
    end, Http).

read_fixture(Name) ->
    {ok, Bytes} = file:read_file(filename:join([retinue_test:fixtures(), Name])),
    json:decode(Bytes).

automatic_search_categories_test() ->
    Base = #{<<"name">> => <<>>, <<"rarity">> => <<"Rare">>, <<"category">> => <<"accessory.ring">>,
             <<"conditions">> => [], <<"properties">> => [], <<"modifiers">> => []},
    Cases = [
        {#{}, false}, {#{<<"rarity">> => <<"Unique">>}, true},
        {#{<<"rarity">> => <<"Unique">>, <<"unidentified">> => true}, false},
        {#{<<"rarity">> => <<"Normal">>}, true},
        {#{<<"rarity">> => <<"Normal">>, <<"conditions">> => [#{<<"text">> => <<"Corrupted">>}]}, false},
        {#{<<"category">> => <<"jewel">>}, false}, {#{<<"category">> => <<"map.waystone">>}, false},
        {#{<<"category">> => <<"weapon.bow">>}, false},
        {#{<<"category">> => <<"flask.charm">>}, true}, {#{<<"category">> => <<"sanctum.relic">>}, true},
        {#{<<"category">> => <<"gem.activegem">>, <<"rarity">> => <<"Gem">>}, true},
        {#{<<"rarity">> => <<"Currency">>}, true},
        {#{<<"rarity">> => <<"Currency">>, <<"trade_unavailable">> => <<"not_in_trade_catalog">>}, false},
        {#{<<"properties">> => [#{<<"text">> => <<"Fractured Item">>}]}, true},
        {#{<<"properties">> => [#{<<"text">> => <<"Quality: +21% (augmented)">>}]}, true},
        {#{<<"category">> => <<"armour.chest">>, <<"properties">> => [#{<<"text">> => <<"Sockets: S S">>}]}, false},
        {#{<<"category">> => <<"armour.chest">>, <<"properties">> => [#{<<"text">> => <<"Sockets: S S S">>}]}, true}],
    lists:foreach(fun({Changes, Expected}) ->
        ?assertEqual({Changes, Expected}, {Changes, maps:get(<<"auto_search">>,
            retinue_poe2_trade_profiles:prepare(maps:merge(Base, Changes)))})
    end, Cases).

parsed_profile_ranges_test() ->
    {ok, Item} = parse(equipment(<<"+35 to maximum Life\n",
        "+35(30-40) to maximum Life\n",
        "12.5(10-15)% reduced Movement Speed\n",
        "Adds 10(8-12) to 20(18-22) Physical Damage\n",
        "Unmapped modifier">>)),
    [Plain, Variable, Reduced, Damage, Unknown] = maps:get(<<"modifiers">>, Item),
    ?assertEqual(<<"+35 to maximum Life">>, maps:get(<<"text">>, Variable)),
    ?assertEqual(<<"12.5% reduced Movement Speed">>, maps:get(<<"text">>, Reduced)),
    ?assertEqual(#{<<"allmods">> => #{<<"min">> => 35}, <<"fuzzy">> => #{<<"min">> => 35}},
                 maps:get(<<"ranges">>, Plain)),
    ?assertMatch(#{<<"fuzzy">> := #{<<"min">> := 32}}, maps:get(<<"ranges">>, Variable)),
    ?assertMatch(#{<<"fuzzy">> := #{<<"min">> := -13.75}}, maps:get(<<"ranges">>, Reduced)),
    ?assertMatch(#{<<"fuzzy">> := #{<<"min">> := 14}}, maps:get(<<"ranges">>, Damage)),
    ?assertEqual(#{<<"allmods">> => #{}, <<"fuzzy">> => #{}}, maps:get(<<"ranges">>, Unknown)).

exact_property_filter_preserves_decimal_value_test() ->
    ?assertMatch(#{<<"allmods">> := #{<<"min">> := 1.13}, <<"fuzzy">> := #{<<"min">> := 1.01}},
        retinue_poe2_trade_profiles:ranges(#{<<"section">> => <<"property">>, <<"id">> => <<"property.aps">>,
            <<"supported">> => true, <<"min">> => 1.13})).

gem_parser_and_filters_test() ->
    {ok, Text} = file:read_file(retinue_test:fixture("poe2_tame_beast.txt")),
    {ok, Item} = parse(Text),
    ?assertMatch(#{<<"base">> := <<"Tame Beast">>, <<"rarity">> := <<"Gem">>}, Item),
    ?assertNot(maps:is_key(<<"item_level">>, Item)),
    ?assertMatch([#{<<"id">> := <<"property.gem_level">>, <<"min">> := 13, <<"selected">> := true,
                   <<"ranges">> := #{<<"allmods">> := #{<<"min">> := 13}, <<"fuzzy">> := #{<<"min">> := 11}}},
                  #{<<"id">> := <<"property.gem_sockets">>, <<"min">> := 2,
                   <<"ranges">> := #{<<"allmods">> := #{<<"min">> := 2, <<"max">> := 2}}}],
                 maps:get(<<"modifiers">>, Item)),
    Request = (search_request())#{<<"base">> => false, <<"filters">> => [
        #{<<"id">> => <<"property.gem_level">>, <<"min">> => 13, <<"max">> => 15},
        #{<<"id">> => <<"property.gem_sockets">>, <<"min">> => 2}]},
    {ok, #{<<"query">> := Query}} = build(Request, Item, leagues()),
    ?assertMatch(#{<<"type">> := <<"Tame Beast">>, <<"stats">> := [#{<<"filters">> := []}],
        <<"filters">> := #{<<"type_filters">> := #{<<"filters">> := #{
            <<"category">> := #{<<"option">> := <<"gem">>}}},
            <<"misc_filters">> := #{<<"filters">> := #{
                <<"gem_level">> := #{<<"min">> := 13, <<"max">> := 15},
                <<"gem_sockets">> := #{<<"min">> := 2}}}}}, Query),
    ?assertNot(maps:is_key(<<"rarity">>, maps:get(<<"filters">>, maps:get(<<"type_filters">>, maps:get(<<"filters">>, Query))))),
    ?assertNot(maps:is_key(<<"identified">>, maps:get(<<"filters">>, maps:get(<<"misc_filters">>, maps:get(<<"filters">>, Query))))),
    {ok, #{<<"query">> := Broad}} = build(
        Request#{<<"filters">> => []}, Item, leagues()),
    ?assertNot(maps:is_key(<<"gem_level">>, maps:get(<<"filters">>, maps:get(<<"misc_filters">>, maps:get(<<"filters">>, Broad))))),
    {ok, Quality} = parse(binary:replace(Text, <<"Level: 13">>, <<"Level: 13\nQuality: +20% (augmented)">>)),
    QualityRequest = Request#{<<"filters">> => [#{<<"id">> => <<"property.quality">>, <<"min">> => 20}]},
    ?assertMatch({ok, #{<<"query">> := #{<<"filters">> := #{<<"type_filters">> := #{
        <<"filters">> := #{<<"quality">> := #{<<"min">> := 20}}}}}}},
        build(QualityRequest, Quality, leagues())),
    ?assertMatch({error, #{<<"reason">> := <<"unsupported_filter">>}},
        build(QualityRequest, Item, leagues())).

currency_and_quest_text_test() ->
    {ok, OmenText} = file:read_file(retinue_test:fixture("poe2_omen.txt")),
    {ok, LogbookText} = file:read_file(retinue_test:fixture("poe2_quest_logbook.txt")),
    {ok, Omen} = parse(OmenText),
    {ok, Logbook} = parse(LogbookText),
    ?assertMatch(#{<<"rarity">> := <<"Currency">>, <<"base">> := <<"Omen of Amelioration">>,
                   <<"modifiers">> := []}, Omen),
    ?assertMatch(#{<<"rarity">> := <<"Quest">>, <<"base">> := <<"Vorana's Logbook">>,
                   <<"modifiers">> := []}, Logbook),
    {ok, #{<<"query">> := Query}} = build(
        (search_request())#{<<"base">> => false}, Omen, leagues()),
    ?assertMatch(#{<<"type">> := <<"Omen of Amelioration">>}, Query),
    #{<<"type_filters">> := #{<<"filters">> := Types},
      <<"misc_filters">> := #{<<"filters">> := Misc}} = maps:get(<<"filters">>, Query),
    ?assertEqual(#{}, Types),
    ?assertEqual(#{}, Misc),
    with_service(fun(Server, Calls, _) ->
        {ok, #{<<"item">> := Resolved}} = retinue_poe2_trade:request(Server,
            #{<<"op">> => <<"trade_item">>, <<"text">> => LogbookText}),
        ?assertMatch(#{<<"trade_unavailable">> := <<"not_in_trade_catalog">>}, Resolved),
        Before = atomics:get(Calls, 1),
        ?assertMatch({error, #{<<"reason">> := <<"item_not_in_trade_catalog">>}},
            retinue_poe2_trade:request(Server, (search_request())#{<<"text">> => LogbookText})),
        ?assertEqual(Before, atomics:get(Calls, 1))
    end, fun http/4),
    with_service(fun(Server, _, _) ->
        {ok, #{<<"item">> := Resolved}} = retinue_poe2_trade:request(Server,
            #{<<"op">> => <<"trade_item">>, <<"text">> => OmenText}),
        ?assertNot(maps:is_key(<<"trade_unavailable">>, Resolved))
    end, fun http/4).

advanced_multiline_and_boolean_test() ->
    Text = equipment(<<"{ Implicit Modifier }\nCulling Strike\n--------\n",
        "{ Prefix Modifier \"Healthy\" (Tier: 1) }\n+82(70-89) to maximum Life\n",
        "10% increased Rarity of Items found\nYour other Modifiers to Rarity of Items found do not apply">>),
    {ok, Item} = parse(Text),
    [Boolean, Life, Ambiguous] = maps:get(<<"modifiers">>, Item),
    ?assertMatch(#{<<"id">> := <<"implicit.stat_1574531783">>, <<"min">> := null,
                   <<"supported">> := true}, Boolean),
    ?assertEqual(82, maps:get(<<"min">>, Life)),
    ?assertMatch(#{<<"id">> := <<"explicit.stat_1602191394,explicit.stat_2261942307">>,
                   <<"supported">> := true}, Ambiguous),
    ?assertMatch({_, _}, binary:match(maps:get(<<"text">>, Ambiguous), <<"\n">>)).

decorated_sections_do_not_promote_flavour_or_affix_names_test() ->
    {ok, Item} = parse(equipment(<<"{ Prefix Modifier \"Fractured Spirit\" (Tier: 1) }\n",
        "+82 to maximum Life\n--------\n+999 to maximum Life\n--------\n",
        "+10 to maximum Life (implicit)">>)),
    ?assertMatch([#{<<"section">> := <<"explicit">>, <<"min">> := 82},
                  #{<<"section">> := <<"implicit">>, <<"min">> := 10}], maps:get(<<"modifiers">>, Item)).

advanced_metadata_test() ->
    {ok, Text} = file:read_file(retinue_test:fixture("poe2_advanced_item.txt")),
    {ok, Item} = parse(Text),
    ?assertEqual(<<"Rings">>, maps:get(<<"item_class">>, Item)),
    [Life, Fire, Physical, Implicit, Future] = maps:get(<<"modifiers">>, Item),
    ?assertMatch(#{<<"decorator">> := #{<<"name">> := <<"Healthy">>,
        <<"affix">> := <<"Prefix">>, <<"tier">> := 2, <<"tags">> := [<<"Life">>]},
        <<"magnitudes">> := [#{<<"value">> := 82, <<"min">> := 70, <<"max">> := 89}],
        <<"min">> := 82, <<"supported">> := true}, Life),
    ?assertMatch(#{<<"decorator">> := #{<<"tags">> := [<<"Elemental">>, <<"Fire">>, <<"Resistance">>]}}, Fire),
    ?assertMatch(#{<<"magnitudes">> := [#{<<"value">> := 10, <<"min">> := 8, <<"max">> := 12},
        #{<<"value">> := 20, <<"min">> := 18, <<"max">> := 22}], <<"min">> := 15.0}, Physical),
    ?assertNot(maps:is_key(<<"decorator">>, Implicit)),
    ?assertMatch(#{<<"section">> := <<"unknown">>, <<"supported">> := false,
        <<"decorator">> := #{<<"name">> := <<"Unmapped">>, <<"tier">> := 4,
                             <<"tags">> := [<<"FutureTag">>], <<"raw">> := _}}, Future).

advanced_metadata_scope_test() ->
    {ok, Item} = parse(equipment(<<"{ Prefix Modifier \"Hybrid\" (Tier: 2) }\n",
        "+82 to maximum Life\nAdds 10 to 20 Physical Damage\n",
        "{ Prefix Modifier \"Hybrid\" (Tier: 2) }\n+20 to maximum Life\n",
        "--------\n+10 to maximum Life\n",
        "{ Future Modifier }\n+15 to maximum Life\n",
        "--------\n+15 to maximum Life (implicit)">>)),
    [A, B, C, Plain, Unknown, Implicit] = maps:get(<<"modifiers">>, Item),
    Group = fun(Row) -> maps:get(<<"group">>, maps:get(<<"decorator">>, Row)) end,
    ?assertEqual(Group(A), Group(B)),
    ?assertNotEqual(Group(A), Group(C)),
    ?assertNot(maps:is_key(<<"decorator">>, Plain)),
    ?assertNot(maps:is_key(<<"decorator">>, Implicit)),
    ?assertMatch(#{<<"supported">> := false, <<"decorator">> := #{<<"raw">> := _}}, Unknown),
    ?assertMatch([#{<<"min">> := 10, <<"max">> := 10, <<"value">> := 10}],
                 maps:get(<<"magnitudes">>, Plain)).

invalid_roll_metadata_stays_untrusted_test() ->
    {ok, Item} = parse(equipment(<<"+82(90-70) to maximum Life\n",
        "{ Prefix Modifier (Tier: 0) }\n+82(1-3) to maximum Life\n",
        "999999999999999999999999 to maximum Life">>)),
    [Reversed, Outside, Huge] = maps:get(<<"modifiers">>, Item),
    ?assertMatch([#{<<"min">> := 70, <<"max">> := 90}], maps:get(<<"magnitudes">>, Reversed)),
    lists:foreach(fun(Row) -> ?assertEqual([], maps:get(<<"magnitudes">>, Row)) end,
                  [Outside, Huge]),
    ?assertNot(maps:is_key(<<"tier">>, maps:get(<<"decorator">>, Outside))),
    ?assertMatch(#{<<"supported">> := false}, Huge).

roll_metadata_follows_stat_captures_test() ->
    {ok, Item} = parse(equipment(<<"12.5(10-15)% reduced Movement Speed\n",
                                  "+82(82) to maximum Life">>)),
    [Reduced, Fixed] = maps:get(<<"modifiers">>, Item),
    ?assertMatch(#{<<"min">> := -12.5, <<"magnitudes">> := [
        #{<<"value">> := -12.5, <<"min">> := -15, <<"max">> := -10}]}, Reduced),
    ?assertMatch(#{<<"magnitudes">> := [#{<<"value">> := 82, <<"min">> := 82, <<"max">> := 82}]}, Fixed),
    {ok, Catalog} = retinue_poe2_trade_item:catalog(#{<<"result">> => [
        #{<<"id">> => <<"explicit">>, <<"entries">> => [
            #{<<"id">> => <<"explicit.test">>, <<"text">> => <<"Gain # Life every 5 seconds">>}]}]}),
    {ok, Literal} = retinue_poe2_trade_item:parse(
        equipment(<<"Gain 12(10-15) Life every 5 seconds">>), Catalog),
    ?assertMatch([#{<<"supported">> := true, <<"magnitudes">> := [
        #{<<"value">> := 12, <<"min">> := 10, <<"max">> := 15}]}], maps:get(<<"modifiers">>, Literal)).

signed_and_invalid_text_test() ->
    {ok, Item} = parse(equipment(<<"-15 to maximum Life\n12.5% increased Movement Speed">>)),
    [A, B] = maps:get(<<"modifiers">>, Item),
    ?assertEqual(-15, maps:get(<<"min">>, A)),
    ?assertEqual(12.5, maps:get(<<"min">>, B)),
    lists:foreach(fun(Text) -> ?assertMatch({error, invalid_item_text}, parse(Text)) end,
                  [<<>>, <<"password">>, <<255>>, binary:copy(<<"a">>, 32769),
                   <<"Rarity: Rare\nName\nBase\n--------\nItem Level: 999">>]),
    {ok, Huge} = parse(equipment(<<"999999999999999999999999 to maximum Life">>)),
    ?assertMatch([#{<<"supported">> := false}], maps:get(<<"modifiers">>, Huge)).

unknown_markers_and_multi_values_test() ->
    {ok, Item} = parse(equipment(<<"Alternating every 5 seconds:\nTake 10% more Damage from Hits\n",
        "Take 20% more Damage over time\n--------\n{ Future Modifier }\n+82 to maximum Life\n",
        "--------\nAdds 20 to 10 Physical Damage\n--------\n{ Augment Modifier }\n+15 to maximum Life">>)),
    [Multi, Unknown, Reversed, Augment] = maps:get(<<"modifiers">>, Item),
    ?assertMatch(#{<<"supported">> := true, <<"min">> := 15.0,
                   <<"id">> := <<"explicit.stat_258955603">>}, Multi),
    ?assertMatch(#{<<"supported">> := false, <<"id">> := null}, Unknown),
    ?assertMatch(#{<<"supported">> := false, <<"resolution">> := <<"unsupported_filter">>}, Reversed),
    ?assertEqual(<<"unknown">>, maps:get(<<"section">>, Unknown)),
    ?assertMatch(#{<<"supported">> := true, <<"id">> := <<"rune.stat_3299347043">>}, Augment).

market_by_name_and_base_test() ->
    Parent = self(),
    HTTP = fun(Method, Path, Headers, Body) ->
        case Method of post -> Parent ! {market, json:decode(Body)}; _ -> ok end,
        http(Method, Path, Headers, Body)
    end,
    with_service(fun(Server, Calls, _) ->
        Ask = fun(R) -> retinue_poe2_trade:request(Server, R) end,
        {ok, #{<<"items">> := Items}} = Ask(#{<<"op">> => <<"market_catalog">>}),
        Base = #{<<"base">> => <<"Felt Cap">>},
        Unique = Base#{<<"name">> => <<"Goldrim">>},
        ?assert(lists:member(Base, Items)),
        ?assert(lists:member(Unique, Items)),
        Req = #{<<"op">> => <<"market_search">>, <<"league">> => <<"Standard">>,
                <<"item">> => Unique, <<"currency">> => <<"divine">>, <<"max_price">> => 1.5},
        [?assertMatch({error, _}, Ask(Req#{<<"max_price">> => N})) || N <- [0, -1, null, 1000000001]],
        ?assertMatch({error, _}, Ask(Req#{<<"currency">> => <<"bad">>})),
        ?assertMatch({error, _}, Ask(Req#{<<"item">> => Unique#{<<"base">> => <<"Omen of Amelioration">>}})),
        ?assertEqual(3, atomics:get(Calls, 1)),
        ?assertMatch({ok, _}, Ask(Req)),
        receive {market, #{<<"query">> := Q}} ->
            ?assertMatch(#{<<"name">> := <<"Goldrim">>, <<"type">> := <<"Felt Cap">>,
                <<"filters">> := #{<<"trade_filters">> := #{<<"filters">> := #{
                    <<"price">> := #{<<"option">> := <<"divine">>, <<"max">> := 1.5}}}}}, Q)
        after 1000 -> error(missing_query) end,
        Count = atomics:get(Calls, 1),
        ?assertMatch({ok, _}, Ask(Req)),
        ?assertEqual(Count, atomics:get(Calls, 1)),
        ?assertMatch({ok, _}, Ask(maps:remove(<<"max_price">>, Req#{<<"item">> => Base}))),
        receive {market, #{<<"query">> := Q2}} ->
            ?assertNot(maps:is_key(<<"name">>, Q2)),
            ?assertMatch(#{<<"type">> := <<"Felt Cap">>}, Q2)
        after 1000 -> error(missing_base_query) end
    end, HTTP).

market_share_folder_test() ->
    with_service(fun(Server, Calls, _) ->
        Ask = fun(Arg) -> retinue_poe2_trade:request(Server, Arg#{<<"op">> => <<"market_share">>}) end,
        Root = #{<<"name">> => <<"Crafting">>, <<"color">> => <<"lavender">>},
        Child = #{<<"name">> => <<"Armour">>, <<"parent">> => 0},
        Stat = #{<<"id">> => <<"explicit.stat_3299347043">>, <<"min">> => 33, <<"disabled">> => false},
        Draft = #{<<"item">> => #{<<"base">> => <<"Felt Cap">>}, <<"status">> => <<"securable">>,
                  <<"ungrouped">> => false, <<"min_price">> => 0,
                  <<"groups">> => [#{<<"mode">> => <<"and">>, <<"filters">> => [Stat]}]},
        Favorite = #{<<"name">> => <<"Caps">>, <<"sort_by">> => <<"ilvl">>, <<"sort">> => <<"desc">>,
                     <<"color">> => <<"cyan">>, <<"market">> => Draft},
        Tree = [Root, Favorite#{<<"parent">> => 0}, Child, Favorite#{<<"parent">> => 2}],
        {ok, #{<<"code">> := <<"exile-market:1:", Data/binary>> = Code}} = Ask(#{<<"entries">> => Tree}),
        #{<<"kind">> := <<"search">>, <<"game">> := <<"poe2">>, <<"type">> := <<"folder">>,
          <<"entry">> := #{<<"favorites">> := [F], <<"children">> := [#{<<"favorites">> := [F]}]}} =
            json:decode(zlib:gunzip(base64:decode(Data))),
        ?assertMatch(#{<<"request">> := #{<<"sort">> := #{<<"ilvl">> := <<"desc">>},
                                           <<"query">> := #{<<"type">> := <<"Felt Cap">>}}}, F),
        ?assertNot(maps:is_key(<<"parent">>, F)),
        ?assertMatch({ok, #{<<"entries">> := Tree, <<"catalog">> := #{<<"stats">> := [_|_]}}},
                     Ask(#{<<"code">> => Code})),
        Bad = Favorite#{<<"market">> => Draft#{<<"item">> => #{<<"base">> => <<"unknown">>}}},
        ?assertMatch({error, _}, Ask(#{<<"entries">> => Tree ++ [Bad#{<<"parent">> => 0}]})),
        ?assertMatch({error, _}, Ask(#{<<"entries">> => [Root, Child#{<<"parent">> => 1}]})),
        ?assertMatch({error, _}, Ask(#{<<"entries">> => Tree ++ [#{<<"name">> => <<"mix">>,
                       <<"parent">> => 0, <<"exchange">> => #{}}]})),
        ?assertEqual(4, atomics:get(Calls, 1))
    end, fun(get, Path, Headers, Body) -> http(get, Path, Headers, Body) end).

market_share_decode_test() ->
    Share = fun(Body) -> <<"exile-market:1:", (base64:encode(zlib:gzip(Body)))/binary>> end,
    Decode = fun(Code) -> retinue_poe2_market_share:prepare(#{<<"code">> => Code}) end,
    Query = #{<<"have">> => [<<"exalted">>], <<"want">> => [<<"chaos">>],
              <<"status">> => #{<<"option">> => <<"online">>}},
    Entry = #{<<"name">> => <<"Orbs">>, <<"request">> => #{<<"engine">> => <<"new">>, <<"query">> => Query}},
    Root = #{<<"game">> => <<"poe2">>, <<"kind">> => <<"exchange">>,
             <<"type">> => <<"favorite">>, <<"entry">> => Entry},
    Code = Share(json:encode(Root)),
    ?assertMatch({ok, import, exchange, [#{<<"exchange">> := #{<<"want">> := [<<"chaos">>]}}]}, Decode(Code)),
    [?assertMatch({error, _}, Decode(Share(json:encode(Bad)))) || Bad <- [
        Root#{<<"game">> => <<"poe1">>}, Root#{<<"kind">> => <<"search">>},
        Root#{<<"type">> => <<"folder">>}, Root#{<<"entry">> => Entry#{<<"color">> => <<"fake">>}},
        Root#{<<"entry">> => Entry#{<<"request">> => #{<<"engine">> => <<"new">>,
              <<"query">> => Query#{<<"account">> => <<"other">>}}}}]],
    [?assertMatch({error, _}, Decode(Bad)) || Bad <- [<<"exile-market:2:ABC">>, <<"exile-market:1:AB">>,
        <<Code/binary, " ">>, binary:copy(<<"A">>, 262145), Share(binary:copy(<<"a">>, 262145))]].

market_link_test() ->
    with_service(fun(Server, Calls, _) ->
        Link = fun(Arg) -> retinue_poe2_trade:request(Server, Arg#{<<"op">> => <<"market_link">>}) end,
        Disabled = #{<<"id">> => <<"implicit.stat_3299347043">>, <<"disabled">> => true},
        Life = #{<<"id">> => <<"explicit.stat_3299347043">>, <<"min">> => 35.5, <<"disabled">> => false},
        Group = #{<<"mode">> => <<"count">>, <<"min">> => 1, <<"filters">> => [Life, Disabled]},
        Draft = #{<<"item">> => #{<<"base">> => <<"Felt Cap">>}, <<"status">> => <<"securable">>,
                  <<"min_price">> => 1.5, <<"max_price">> => 7, <<"ungrouped">> => true,
                  <<"item_level">> => #{<<"min">> => 21}, <<"groups">> => [Group]},
        Request = Draft#{<<"league">> => <<"Standard">>},
        {ok, #{<<"url">> := Url}} = Link(#{<<"market">> => Request}),
        ?assertMatch(<<"https://pathofexile2.com/trade/search/poe2/Standard/", _/binary>>, Url),
        Other = binary:replace(Url, <<"/Standard/">>, <<"/Other%20League/">>),
        {ok, #{<<"catalog">> := #{<<"stats">> := Stats}, <<"market">> := Draft}} = Link(#{<<"url">> => Other}),
        ?assert(length(Stats) >= 2),
        ?assertMatch({error, _}, Link(#{<<"url">> => Url, <<"market">> => Request})),
        ?assertMatch({error, _}, Link(#{<<"market">> => Request#{<<"max_price">> => 1}})),
        ?assertEqual(4, atomics:get(Calls, 1))
    end, fun(get, Path, Headers, Body) -> http(get, Path, Headers, Body) end).

trade_link_input_test() ->
    Prefix = <<"https://pathofexile2.com/trade/search/poe2/Standard/">>,
    Url = fun(B) ->
        Token = base64:encode(B, #{mode => urlsafe, padding => false}),
        <<Prefix/binary, Token/binary>>
    end,
    Decode = fun(B) -> retinue_poe2_trade_link:decode(Url(zlib:gzip(B))) end,
    Query = #{<<"type">> => <<"Gold Ring">>, <<"stats">> => [],
              <<"status">> => #{<<"option">> => <<"securable">>}},
    Bytes = zlib:gzip(json:encode(Query)),
    Valid = Url(Bytes),
    ?assertMatch({ok, market, #{<<"item">> := #{<<"base">> := <<"Gold Ring">>}}},
                 retinue_poe2_trade_link:decode(Valid)),
    lists:foreach(fun({From, To}) ->
        ?assertMatch({ok, market, _}, retinue_poe2_trade_link:decode(binary:replace(Valid, From, To)))
    end, [{<<"/trade/">>, <<"/de/trade/">>},
          {<<"pathofexile2.com/trade/">>, <<"www.pathofexile.com/trade2/">>}]),
    lists:foreach(fun(Bad) -> ?assertMatch({error, _}, retinue_poe2_trade_link:decode(Bad)) end,
        [binary:replace(Valid, <<"pathofexile2.com">>, <<"pathofexile2.com.invalid">>),
         binary:replace(Valid, <<"https:">>, <<"http:">>),
         binary:replace(Valid, <<"/poe2/">>, <<"/poe1/">>),
         binary:replace(Valid, <<"/search/">>, <<"/exchange/">>),
         <<Valid/binary, "?x=1">>, Url(binary:part(Bytes, 0, byte_size(Bytes) - 1)),
         Url(<<Bytes/binary, Bytes/binary>>), Url(<<"invalid compressed search">>)]),
    ?assertMatch({error, #{<<"reason">> := <<"result_id_is_not_a_trade_query">>}},
                 retinue_poe2_trade_link:decode(<<Prefix/binary, "a34B7">>)),
    ?assertMatch({error, #{<<"reason">> := <<"trade_link_too_long">>}},
                 retinue_poe2_trade_link:decode(binary:copy(<<"a">>, 16385))),
    ?assertMatch({error, #{<<"reason">> := <<"trade_query_too_large">>}}, Decode(binary:copy(<<" ">>, 65537))),
    ?assertMatch({error, #{<<"reason">> := <<"trade_query_too_deep">>}}, Decode(binary:copy(<<"[">>, 18))),
    ?assertMatch({error, #{<<"reason">> := <<"duplicate_query_key">>}}, Decode(<<"{\"a\":0,\"a\":1}">>)),
    ?assertMatch({error, #{<<"reason">> := <<"unsupported_trade_filter">>}},
                 Decode(json:encode(Query#{<<"filters">> => #{<<"armour_filters">> => #{}}}))),
    ?assertMatch({error, _}, Decode(json:encode(Query#{<<"stats">> =>
        [#{<<"type">> => <<"and">>, <<"disabled">> => true, <<"filters">> => [#{<<"id">> => <<"life">>}]}]}))).

market_stats_test() ->
    Parent = self(),
    HTTP = fun(Method, Path, Headers, Body) ->
        case Method of post -> Parent ! {criteria, json:decode(Body)}; _ -> ok end,
        http(Method, Path, Headers, Body)
    end,
    with_service(fun(Server, Calls, _) ->
        Ask = fun(R) -> retinue_poe2_trade:request(Server, R) end,
        {ok, Base} = Ask(#{<<"op">> => <<"market_catalog">>}),
        ?assertNot(maps:is_key(<<"stats">>, Base)),
        {ok, #{<<"stats">> := Stats}} = Ask(#{<<"op">> => <<"market_catalog">>, <<"include_stats">> => true}),
        Id = <<"explicit.stat_3299347043">>,
        ?assert(lists:member(#{<<"id">> => Id, <<"numeric">> => true, <<"text">> => <<"# to maximum Life">>}, Stats)),
        Before = atomics:get(Calls, 1),
        Req = #{<<"op">> => <<"market_search">>, <<"item">> => #{<<"base">> => <<"Felt Cap">>},
                <<"league">> => <<"Standard">>},
        Life = #{<<"id">> => Id, <<"min">> => 35, <<"max">> => 75.5},
        With = fun(Fs) -> Req#{<<"groups">> => [#{<<"mode">> => <<"and">>, <<"filters">> => Fs}]} end,
        [?assertMatch({error, _}, Ask(With(Bad))) ||
            Bad <- [[Life, Life], [Life#{<<"max">> => 5}], [Life#{<<"id">> => <<"fake.stat">>}],
                    lists:duplicate(33, Life)]],
        ?assertEqual(Before, atomics:get(Calls, 1)),
        Query = With([Life, #{<<"id">> => <<"implicit.stat_3299347043">>}]),
        ?assertMatch({ok, _}, Ask(Query)),
        receive {criteria, #{<<"query">> := Q}} ->
            ?assertMatch([#{<<"type">> := <<"and">>, <<"filters">> := [
                #{<<"id">> := Id, <<"value">> := #{<<"min">> := 35, <<"max">> := 75.5}},
                #{<<"id">> := <<"implicit.stat_3299347043">>, <<"value">> := #{}}]}], maps:get(<<"stats">>, Q))
        after 1000 -> error(missing_filtered_query) end,
        ?assertMatch({ok, _}, Ask(Query)),
        ?assertEqual(Before + 1, atomics:get(Calls, 1))
    end, HTTP).

market_stat_kinds_test() ->
    {ok, Catalog} = retinue_poe2_trade_item:catalog(#{<<"result">> => [
        #{<<"id">> => <<"explicit">>, <<"entries">> => [
            #{<<"id">> => <<"explicit.immune">>, <<"text">> => <<"Immune to [Curse|Curses]">>},
            #{<<"id">> => <<"explicit.choice">>, <<"text">> => <<"Skill #">>, <<"option">> => #{}},
            #{<<"id">> => <<"explicit.kind">>, <<"text">> => <<"Kind">>, <<"option">> => #{
                <<"options">> => [#{<<"id">> => 7, <<"text">> => <<"Number">>},
                                  #{<<"id">> => <<"7">>, <<"text">> => <<"Text">>}]}}]},
        #{<<"id">> => <<"pseudo">>, <<"entries">> => [
            #{<<"id">> => <<"pseudo.res">>, <<"text">> => <<"# total resistances">>}]}]}),
    Stats = retinue_poe2_trade_item:market_stats(Catalog, all),
    ?assertEqual(3, length(Stats)),
    [Kind] = [S || #{<<"id">> := <<"explicit.kind">>} = S <- Stats],
    ?assertMatch(#{<<"numeric">> := false, <<"options">> := [
        #{<<"id">> := <<"n:7">>}, #{<<"id">> := <<"s:7">>}]}, Kind),
    ?assert(lists:member(#{<<"id">> => <<"explicit.immune">>, <<"text">> => <<"Immune to Curses">>,
                           <<"numeric">> => false}, Stats)),
    ?assert(lists:member(#{<<"id">> => <<"pseudo.res">>, <<"text">> => <<"# total resistances">>,
                           <<"numeric">> => true}, Stats)).

market_group_query_test() ->
    {ok, Options} = retinue_poe2_trade_query:options(filter_fixture()),
    Items = #{bases => [<<"Ring">>], uniques => #{}},
    Catalog = [#{<<"id">> => <<"explicit.life">>, <<"numeric">> => true},
               #{<<"id">> => <<"explicit.immune">>, <<"numeric">> => false},
               #{<<"id">> => <<"mercenary.skill">>, <<"numeric">> => false},
               #{<<"id">> => <<"explicit.kind">>, <<"numeric">> => false,
                 <<"options">> => [#{<<"id">> => <<"s:7">>}, #{<<"id">> => <<"n:7">>}]}],
    Base = #{<<"item">> => #{<<"base">> => <<"Ring">>}, <<"league">> => <<"Standard">>,
             <<"rarity">> => <<"rare">>, <<"item_level">> => #{<<"min">> => 70}},
    Build = fun(Groups) -> retinue_poe2_trade_query:build_market(Base#{<<"groups">> => Groups},
                                          Items, leagues(), Options, Catalog) end,
    Life = #{<<"id">> => <<"explicit.life">>, <<"min">> => 30},
    Immune = #{<<"id">> => <<"explicit.immune">>},
    Kind = #{<<"id">> => <<"explicit.kind">>},
    Count = #{<<"mode">> => <<"count">>, <<"min">> => 1, <<"max">> => 2,
              <<"filters">> => [Life, Immune]},
    Not = #{<<"mode">> => <<"not">>, <<"filters">> => [Kind#{<<"option">> => <<"n:7">>}]},
    If = #{<<"mode">> => <<"if">>, <<"filters">> => [Kind#{<<"option">> => <<"s:7">>}]},
    Mercenary = #{<<"mode">> => <<"mercenary">>, <<"min">> => 2,
                  <<"filters">> => [#{<<"id">> => <<"mercenary.skill">>}]},
    {ok, #{<<"query">> := Query}} = Build([Count, Not, If, Mercenary]),
    ?assertMatch(#{<<"filters">> := #{
        <<"type_filters">> := #{<<"filters">> := #{<<"rarity">> := #{<<"option">> := <<"rare">>}}},
        <<"misc_filters">> := #{<<"filters">> := #{<<"ilvl">> := #{<<"min">> := 70}}}},
        <<"stats">> := [#{<<"type">> := <<"count">>, <<"value">> := #{<<"min">> := 1, <<"max">> := 2}},
            #{<<"type">> := <<"not">>, <<"filters">> := [#{<<"value">> := #{<<"option">> := 7}}]},
            #{<<"type">> := <<"if">>, <<"filters">> := [#{<<"value">> := #{<<"option">> := <<"7">>}}]},
            #{<<"type">> := <<"mercenary">>, <<"value">> := #{<<"min">> := 2}}]}, Query),
    [?assertMatch({error, _}, Build([Bad])) || Bad <- [
        Count#{<<"min">> => 3}, Count#{<<"max">> => 3}, Count#{<<"filters">> => [Life, Life]},
        Not#{<<"mode">> => <<"weight">>}, Not#{<<"max">> => 1}, Not#{<<"filters">> => []},
        Not#{<<"filters">> => [Kind]}, Not#{<<"filters">> => [Kind#{<<"option">> => <<"n:8">>}]},
        Not#{<<"filters">> => [Life#{<<"option">> => <<"s:7">>}]},
        Not#{<<"filters">> => [Immune#{<<"min">> => 1}]}, Mercenary#{<<"filters">> => [Life]}]],
    ?assertMatch({error, _}, Build(lists:duplicate(17, Count))).

query_identity_test() ->
    {ok, Rare} = parse(item()),
    {ok, #{<<"query">> := Query}} = build(search_request(), Rare, leagues()),
    ?assertNot(maps:is_key(<<"name">>, Query)),
    ?assertEqual(<<"Felt Cap">>, maps:get(<<"type">>, Query)),
    ?assertMatch(#{<<"stats">> := [#{<<"filters">> := []}],
                   <<"filters">> := #{<<"type_filters">> := #{<<"filters">> := #{
                       <<"rarity">> := #{<<"option">> := <<"rare">>}}},
                       <<"misc_filters">> := #{<<"filters">> := #{
                       <<"corrupted">> := #{<<"option">> := <<"true">>}}}}}, Query),
    {ok, Unique} = parse(unique()),
    {ok, #{<<"query">> := UniqueQuery}} = build(
        (search_request())#{<<"base">> => false, <<"status">> => <<"any">>}, Unique, leagues()),
    ?assertMatch(#{<<"name">> := <<"Goldrim">>, <<"type">> := <<"Felt Cap">>,
                   <<"status">> := #{<<"option">> := <<"any">>}}, UniqueQuery),
    Unidentified = Unique#{<<"name">> => <<>>, <<"unidentified">> => true},
    ?assertMatch({error, #{<<"reason">> := <<"unidentified_unique">>}},
        build(search_request(), Unidentified, leagues())),
    {ok, #{<<"query">> := Broad}} = build(
        (search_request())#{<<"base">> => false}, Rare, leagues()),
    ?assertNot(maps:is_key(<<"type">>, Broad)).

filter_validation_test() ->
    {ok, Item} = parse(item()),
    Filter = #{<<"id">> => <<"explicit.stat_3299347043">>, <<"min">> => -5, <<"max">> => 100.5},
    Build = fun(F) -> build(
        (search_request())#{<<"filters">> => F}, Item, leagues()) end,
    ?assertMatch({ok, #{<<"query">> := #{<<"stats">> := [#{<<"filters">> := [#{
        <<"value">> := #{<<"min">> := -5, <<"max">> := 100.5}}]}]}}}, Build([Filter])),
    lists:foreach(fun(F) -> ?assertMatch({error, _}, Build([F])) end,
        [Filter#{<<"min">> => <<"5">>}, Filter#{<<"min">> => true},
         Filter#{<<"min">> => 1.0e200}, Filter#{<<"max">> => -10},
         Filter#{<<"id">> => <<"explicit.stat_53045048">>},
         Filter#{<<"id">> => <<"explicit.stat_3917489142">>},
         Filter#{<<"id">> => <<"invented">>}, Filter#{<<"disabled">> => true}]),
    ?assertMatch({error, #{<<"reason">> := <<"duplicate_filter">>}}, Build([Filter, Filter])),
    ?assertMatch({error, _}, Build(lists:duplicate(33, Filter))),
    ?assertMatch({error, _}, Build(<<"bad">>)),
    ?assertMatch({error, #{<<"reason">> := <<"invalid_league">>}},
        build((search_request())#{<<"league">> => <<"old league">>}, Item, leagues())).

metadata_backed_search_options_test() ->
    {ok, Options} = retinue_poe2_trade_query:options(filter_fixture()),
    ?assertEqual([<<"currency">>, <<"indexed">>, <<"rarity">>, <<"status">>], lists:sort(maps:keys(Options))),
    {ok, Item} = parse(item()),
    {ok, #{<<"query">> := Default}} = build(search_request(), Item, leagues()),
    ?assertEqual(#{<<"option">> => <<"securable">>}, maps:get(<<"status">>, Default)),
    lists:foreach(fun(Status) ->
        {ok, #{<<"query">> := Query}} = build((search_request())#{<<"status">> => Status}, Item, leagues()),
        ?assertEqual(#{<<"option">> => Status}, maps:get(<<"status">>, Query))
    end, [maps:get(<<"id">>, Choice) || Choice <- maps:get(<<"status">>, Options)]),
    Request = (search_request())#{<<"rarity">> => null, <<"currency">> => <<"divine">>,
        <<"indexed">> => <<"1day">>, <<"sort">> => <<"desc">>,
        <<"item_level">> => #{<<"min">> => 75, <<"max">> => 85}},
    {ok, #{<<"sort">> := #{<<"price">> := <<"desc">>}, <<"query">> := Query}} = build(Request, Item, leagues()),
    lists:foreach(fun(Key) ->
        {ok, Sorted} = build(Request#{<<"sort_by">> => Key}, Item, leagues()),
        ?assertEqual(#{Key => <<"desc">>}, maps:get(<<"sort">>, Sorted))
    end, [<<"ilvl">>, <<"quality">>, <<"indexed">>, <<"lvl">>, <<"dps">>, <<"gem_level">>, <<"gem_sockets">>]),
    #{<<"type_filters">> := #{<<"filters">> := Types},
      <<"trade_filters">> := #{<<"filters">> := Trade},
      <<"misc_filters">> := #{<<"filters">> := Misc}} = maps:get(<<"filters">>, Query),
    ?assertNot(maps:is_key(<<"rarity">>, Types)),
    ?assertEqual(#{<<"min">> => 0, <<"option">> => <<"divine">>}, maps:get(<<"price">>, Trade)),
    ?assertEqual(#{<<"option">> => <<"true">>}, maps:get(<<"collapse">>, Trade)),
    ?assertEqual(#{<<"option">> => <<"1day">>}, maps:get(<<"indexed">>, Trade)),
    ?assertEqual(#{<<"min">> => 75, <<"max">> => 85}, maps:get(<<"ilvl">>, Misc)),
    lists:foreach(fun({Key, Value}) ->
        ?assertMatch({error, _}, build((search_request())#{Key => Value}, Item, leagues()))
    end, [{<<"status">>, <<"made-up">>}, {<<"rarity">>, <<"future">>},
          {<<"currency">>, <<"dollars">>}, {<<"indexed">>, <<"tomorrow">>},
          {<<"sort">>, <<"wrong">>}, {<<"sort_by">>, <<"account">>}, {<<"item_level">>, #{<<"min">> => 101}},
          {<<"item_level">>, #{<<"min">> => 12.5}},
          {<<"item_level">>, #{<<"min">> => 80, <<"max">> => 70}}]),
    {ok, Unique} = parse(unique()),
    ?assertMatch({error, _}, build(Request, Unique, leagues())),
    ?assertEqual({error, invalid_filter_metadata}, retinue_poe2_trade_query:options(#{<<"result">> => []})).

listing_metadata_test() ->
    {ok, 200, _, Bytes} = http(get, <<"/api/trade2/fetch/1,2,3,4,5,6,7,8,9,10?query=test">>, [], <<>>),
    #{<<"result">> := [Row]} = json:decode(Bytes),
    Item = (maps:get(<<"item">>, Row))#{<<"properties">> => [#{<<"name">> => <<"Quality">>,
        <<"values">> => [[<<"+20%">>, 0]]}]},
    {ok, [Listing]} = retinue_poe2_trade_query:listings(#{<<"result">> => [Row#{<<"item">> => Item}]}),
    {ok, Time} = retinue_time:parse(<<"2025-02-17T09:15:53Z">>),
    ?assertEqual(Time div 1000, maps:get(<<"indexed_at">>, Listing)),
    ?assertEqual(20, maps:get(<<"quality">>, Listing)).

listing_stat_ids_are_all_or_nothing_test() ->
    {ok, 200, _, Bytes} = http(get, <<"/api/trade2/fetch/1,2,3,4,5,6,7,8,9,10?query=test">>, [], <<>>),
    #{<<"result">> := [Row]} = json:decode(Bytes),
    Listing = fun(Hashes) ->
        Item = (maps:get(<<"item">>, Row))#{<<"extended">> => #{<<"hashes">> => Hashes}},
        {ok, [L]} = retinue_poe2_trade_query:listings(#{<<"result">> => [Row#{<<"item">> => Item}]}),
        maps:get(<<"stat_ids">>, L, absent)
    end,
    Life = [<<"explicit.life">>, [0, 1]],
    ?assertEqual([<<"explicit.life">>, <<"implicit.life">>],
        Listing(#{<<"explicit">> => [Life, Life], <<"implicit">> => [[<<"implicit.life">>, [2]]]})),
    [?assertEqual(absent, Listing(Bad)) || Bad <- [
        null, #{}, #{<<"explicit">> => [Life, []]}, #{<<"explicit">> => [Life, [123]]},
        #{<<"implicit">> => null, <<"explicit">> => [Life]}, #{<<"explicit">> => lists:duplicate(33, Life)}]].

listing_item_preview_test() ->
    Item = #{<<"name">> => <<"Beast Circle">>, <<"typeLine">> => <<"Gold Ring">>,
        <<"frameType">> => 2, <<"ilvl">> => 84, <<"identified">> => true,
        <<"corrupted">> => true, <<"explicitMods">> => [<<"+90 to maximum Life">>],
        <<"implicitMods">> => [<<"10% increased Rarity of Items found">>],
        <<"requirements">> => [#{<<"name">> => <<"Level">>, <<"values">> => [[<<"65">>, 0]]}],
        <<"properties">> => [#{<<"name">> => <<"Quality">>, <<"values">> => [[<<"+20%">>, 0]]}]},
    Row = #{<<"id">> => <<"listing">>, <<"item">> => Item,
        <<"listing">> => #{<<"type">> => <<"secure">>,
            <<"price">> => #{<<"amount">> => 40, <<"currency">> => <<"exalted">>},
            <<"account">> => #{<<"name">> => <<"Example">>}}},
    {ok, [Listing]} = retinue_poe2_trade_query:listings(#{<<"result">> => [Row]}),
    ?assertEqual(<<"secure">>, maps:get(<<"type">>, Listing)),
    ?assertEqual(65, maps:get(<<"required_level">>, Listing)),
    Preview = maps:get(<<"item">>, Listing),
    ?assertEqual(<<"Rare">>, maps:get(<<"rarity">>, Preview)),
    ?assertMatch([#{<<"text">> := <<"Quality: +20%">>, <<"spans">> := [#{<<"kind">> := 0}]},
                  #{<<"text">> := <<"Requires Level: 65">>, <<"spans">> := [#{<<"start">> := 16}]}],
                 maps:get(<<"properties">>, Preview)),
    ?assertMatch([#{<<"section">> := <<"implicit">>}, #{<<"section">> := <<"explicit">>,
        <<"text">> := <<"+90 to maximum Life">>, <<"supported">> := false}], maps:get(<<"modifiers">>, Preview)),
    ?assertMatch([#{<<"text">> := <<"Corrupted">>}], maps:get(<<"conditions">>, Preview)),
    BadFields = Item#{<<"requirements">> => null, <<"properties">> => null, <<"explicitMods">> => null},
    ?assertMatch({ok, [_]}, retinue_poe2_trade_query:listings(#{<<"result">> => [Row#{<<"item">> => BadFields}]})).

listing_armour_with_keyword_links_and_structured_mods_test() ->
    Item = #{<<"frameType">> => 2, <<"ilvl">> => 16, <<"typeLine">> => <<"[Pathfinder Coat]">>,
        <<"properties">> => [
            #{<<"type">> => 109, <<"name">> => <<"Body Armour">>, <<"values">> => []},
            #{<<"type">> => 6, <<"name">> => <<"[Quality]">>, <<"values">> => [[<<"+20%">>, 1]]},
            #{<<"type">> => 17, <<"name">> => <<"[Evasion|Evasion Rating]">>,
              <<"values">> => [[<<"124">>, 1]]}],
        <<"requirements">> => [
            #{<<"name">> => <<"Level">>, <<"values">> => [[<<"11">>, 0]]},
            #{<<"name">> => <<"[Dexterity|Dex]">>, <<"displayMode">> => 1,
              <<"values">> => [[<<"21">>, 0]]}],
        <<"runeMods">> => [<<"+12 to [Life|maximum Life]">>],
        <<"explicitMods">> => [#{<<"description">> => <<"+46 to [Evasion] Rating">>,
                                <<"mods">> => [#{<<"magnitudes">> => []}]},
                               null, #{<<"description">> => []},
                               #{<<"description">> => <<"+31% to all [ElementalDamage|Elemental] [Resistances]">>}],
        <<"duplicated">> => true, <<"doubleCorrupted">> => true},
    Row = #{<<"id">> => <<"coat">>, <<"item">> => Item, <<"listing">> => #{
        <<"price">> => #{<<"amount">> => 2, <<"currency">> => <<"transmute">>},
        <<"account">> => #{<<"name">> => <<"Example">>}}},
    {ok, [#{<<"item">> := Details, <<"base">> := <<"Pathfinder Coat">>,
            <<"quality">> := 20, <<"required_level">> := 11}]} =
        retinue_poe2_trade_query:listings(#{<<"result">> => [Row]}),
    ?assertMatch(#{<<"properties">> := [#{<<"text">> := <<"Quality: +20%">>},
                    #{<<"text">> := <<"Evasion Rating: 124">>},
                    #{<<"text">> := <<"Requires Level: 11, 21 Dex">>}],
                  <<"modifiers">> := [#{<<"text">> := <<"+12 to maximum Life">>},
                    #{<<"text">> := <<"+46 to Evasion Rating">>},
                    #{<<"text">> := <<"+31% to all Elemental Resistances">>}],
                  <<"conditions">> := [#{<<"text">> := <<"Mirrored">>},
                    #{<<"text">> := <<"Twice Corrupted">>}]}, Details).

listing_spans_refer_to_utf8_bytes_after_substitution_test() ->
    Item = #{<<"properties">> => [
        #{<<"name">> => <<"D", 16#e9/utf8, "gats {1} / {0} / {1}">>, <<"displayMode">> => 3,
          <<"values">> => [[<<"{1}">>, 4], [<<"19">>, 6]]},
        #{<<"name">> => <<"Elemental Damage">>, <<"values">> => [[<<"1-2">>, 4], [<<"3-4">>, 5], [<<"5-6">>, 6]]}],
        <<"requirements">> => [
            #{<<"name">> => <<"Level">>, <<"values">> => [[<<"45">>, 0]]},
            #{<<"name">> => <<"Str">>, <<"displayMode">> => 1, <<"values">> => [[<<"80">>, 2]]}]},
    #{<<"properties">> := Props} = retinue_poe2_trade_item:from_listing(Item),
    Values = fun(#{<<"text">> := Text, <<"spans">> := Spans}) ->
        [{binary:part(Text, Start, End - Start), Kind}
            || #{<<"start">> := Start, <<"end">> := End, <<"kind">> := Kind} <- Spans]
    end,
    ?assertEqual([[{<<"19">>, 6}, {<<"{1}">>, 4}, {<<"19">>, 6}],
                  [{<<"1-2">>, 4}, {<<"3-4">>, 5}, {<<"5-6">>, 6}],
                  [{<<"45">>, 0}, {<<"80">>, 2}]], lists:map(Values, Props)).

listing_property_formats_test() ->
    Item = #{<<"properties">> => [
        #{<<"name">> => <<"{0} to {1} Damage">>, <<"displayMode">> => 3,
          <<"values">> => [[<<"10">>, 0], [<<"20">>, 0]]},
        #{<<"name">> => <<"Armour">>, <<"displayMode">> => 1, <<"values">> => [[<<"100">>, 0]]}]},
    ?assertMatch(#{<<"properties">> := [#{<<"text">> := <<"10 to 20 Damage">>},
                                        #{<<"text">> := <<"100 Armour">>}]},
                 retinue_poe2_trade_item:from_listing(Item)),
    ?assertMatch(#{<<"rarity">> := <<"Unknown">>, <<"item_level">> := null},
                 retinue_poe2_trade_item:from_listing(#{<<"frameType">> => 99, <<"ilvl">> => -1})).

listing_dps_uses_actual_weapon_rolls_test() ->
    Property = fun(Name, Value) -> #{<<"name">> => Name, <<"values">> => [[Value, 0]]} end,
    Physical = Property(<<"Physical Damage">>, <<"10-20">>),
    Speed = Property(<<"Attacks per Second">>, <<"1.50">>),
    Elemental = Property(<<"Elemental Damage">>, <<"2-4, 1-3">>),
    Row = #{<<"id">> => <<"weapon">>, <<"listing">> => #{<<"account">> => #{<<"name">> => <<"A">>},
        <<"price">> => #{<<"amount">> => 1, <<"currency">> => <<"exalted">>}}},
    Rows = fun(Props) -> retinue_poe2_trade_query:listings(#{<<"result">> => [
        Row#{<<"item">> => #{<<"properties">> => Props}}]}) end,
    ?assertMatch({ok, [#{<<"dps">> := 30.0}]}, Rows([Physical, Elemental, Speed])),
    lists:foreach(fun(Props) ->
        {ok, [Listing]} = Rows(Props),
        ?assertNot(maps:is_key(<<"dps">>, Listing))
    end, [[Physical], [Speed], [Physical, Speed, Physical],
          [Physical, Speed, Property(<<"Elemental Damage">>, <<"unknown">>)]]).

returned_listing_count_test() ->
    ?assertMatch({ok, #{<<"total">> := 5000, <<"returned">> := 2}, [<<"one">>, <<"two">>]},
        retinue_poe2_trade_query:search_result(#{<<"id">> => <<"search">>, <<"total">> => 5000,
                                              <<"result">> => [<<"one">>, <<"two">>]}, <<"Standard">>)).

item_condition_filters_test() ->
    Plain = binary:replace(equipment(<<"+82 to maximum Life">>), <<"\n--------\nCorrupted">>, <<>>),
    {ok, Modifiable} = parse(Plain),
    ?assertMatch([#{<<"id">> := <<"modifiable">>, <<"text">> := <<"Modifiable">>}],
                 maps:get(<<"conditions">>, Modifiable)),
    {ok, #{<<"query">> := Query}} = build(search_request(), Modifiable, leagues()),
    Misc = maps:get(<<"filters">>, maps:get(<<"misc_filters">>, maps:get(<<"filters">>, Query))),
    ?assertEqual(#{<<"corrupted">> => #{<<"option">> => <<"false">>},
                   <<"twice_corrupted">> => #{<<"option">> => <<"false">>},
                   <<"sanctified">> => #{<<"option">> => <<"false">>},
                   <<"mirrored">> => #{<<"option">> => <<"false">>}}, Misc),
    {ok, #{<<"query">> := Any}} = build((search_request())#{<<"conditions">> => []}, Modifiable, leagues()),
    ?assertEqual(#{}, maps:get(<<"filters">>, maps:get(<<"misc_filters">>, maps:get(<<"filters">>, Any)))),
    lists:foreach(fun(State) ->
        {ok, Item} = parse(<<Plain/binary, "\n--------\n", State/binary>>),
        ?assertNot(lists:any(fun(C) -> maps:get(<<"id">>, C) =:= <<"modifiable">> end,
                            maps:get(<<"conditions">>, Item))),
        ?assertEqual(1, length(maps:get(<<"modifiers">>, Item)))
    end, [<<"Mirrored">>, <<"Unmodifiable">>, <<"Sanctified">>, <<"Corrupted">>, <<"Twice Corrupted">>]),
    ?assertMatch({error, _}, build((search_request())#{<<"conditions">> => [<<"mirrored">>]}, Modifiable, leagues())),
    ?assertMatch({error, _}, build((search_request())#{<<"conditions">> => [<<"modifiable">>, <<"modifiable">>]}, Modifiable, leagues())).

freshness_test() ->
    ?assertEqual(#{store => true, expires => 1030}, retinue_poe2_trade_http:freshness(
        #{<<"cache-control">> => <<"public, max-age=60">>, <<"age">> => <<"30">>}, 1000)),
    ?assertEqual(#{store => false, expires => 1000}, retinue_poe2_trade_http:freshness(
        #{<<"cache-control">> => <<"no-store, max-age=999">>}, 1000)),
    ?assertEqual(#{store => true, expires => 1000}, retinue_poe2_trade_http:freshness(
        #{<<"cache-control">> => <<"no-cache, max-age=999">>}, 1000)),
    Headers = retinue_poe2_trade_http:headers([{<<"ETag">>, <<"tag">>},
        {<<"Set-Cookie">>, <<"must-not-be-retained">>}, {<<"Last-Modified">>, <<"date">>}]),
    ?assertNot(maps:is_key(<<"set-cookie">>, Headers)),
    ?assertEqual([{<<"if-none-match">>, <<"tag">>}, {<<"if-modified-since">>, <<"date">>}],
                  retinue_poe2_trade_http:validators(Headers)).

rate_limits_test() ->
    Headers = #{<<"x-rate-limit-policy">> => <<"trade-search">>,
                <<"x-rate-limit-rules">> => <<"Ip, Account">>,
                <<"x-rate-limit-ip">> => <<"5:10:60,15:60:120,600:21600:3600">>,
                <<"x-rate-limit-ip-state">> => <<"5:10:0,15:60:0,600:21600:0">>,
                <<"x-rate-limit-account">> => <<"20:60:120">>,
                <<"x-rate-limit-account-state">> => <<"2:60:0">>},
    Limits = retinue_poe2_trade_http:observe(search, 200, Headers, #{}, 1000),
    ?assertEqual(21600, retinue_poe2_trade_http:cooldown(search, Limits, 1000)),
    ?assertEqual(0, retinue_poe2_trade_http:cooldown(fetch, Limits, 1000)),
    ?assertEqual(0, retinue_poe2_trade_http:cooldown(search, Limits, 22600)),
    Limited = retinue_poe2_trade_http:observe(fetch, 429, #{<<"retry-after">> => <<"12">>}, #{}, 1000),
    ?assertEqual(12, retinue_poe2_trade_http:cooldown(search, Limited, 1000)),
    ?assertEqual(7, retinue_poe2_trade_http:cooldown(fetch, Limited, 1005)),
    ?assertEqual(60, retinue_poe2_trade_http:cooldown(fetch,
        retinue_poe2_trade_http:observe(fetch, 429, #{}, #{}, 1000), 1000)),
    ?assertEqual(12, retinue_poe2_trade_http:retry_after(<<"Thu, 01 Jan 1970 00:16:52 GMT">>, 1000)),
    ?assertEqual(0, retinue_poe2_trade_http:retry_after(<<"nonsense">>, 1000)).

automatic_search_rate_budget_test() ->
    ?assert(retinue_poe2_trade_http:automatic_allowed(#{}, 1000)),
    Headers = #{<<"x-rate-limit-policy">> => <<"shared">>, <<"x-rate-limit-rules">> => <<"Ip">>,
        <<"x-rate-limit-ip">> => <<"4:10:60">>, <<"x-rate-limit-ip-state">> => <<"2:10:0">>},
    Two = retinue_poe2_trade_http:observe(search, 200, Headers, #{}, 1000),
    ?assert(retinue_poe2_trade_http:automatic_allowed(Two, 1000)),
    Three = retinue_poe2_trade_http:spend(search, Two, 1000),
    ?assertEqual(0, retinue_poe2_trade_http:cooldown(search, Three, 1000)),
    ?assertNot(retinue_poe2_trade_http:automatic_allowed(Three, 1000)),
    ?assert(retinue_poe2_trade_http:automatic_allowed(Three, 1010)),
    Shared = retinue_poe2_trade_http:observe(fetch, 200,
        Headers#{<<"x-rate-limit-ip-state">> => <<"3:10:0">>}, Two, 1000),
    ?assertNot(retinue_poe2_trade_http:automatic_allowed(Shared, 1000)),
    Blocked = retinue_poe2_trade_http:observe(fetch, 429, #{<<"retry-after">> => <<"12">>}, #{}, 1000),
    ?assertNot(retinue_poe2_trade_http:automatic_allowed(Blocked, 1000)),
    ?assert(retinue_poe2_trade_http:automatic_allowed(Blocked, 1012)).

rate_budget_projects_shared_windows_and_remaining_cooldown_test() ->
    Headers = #{<<"x-rate-limit-policy">> => <<"shared">>, <<"x-rate-limit-rules">> => <<"ip">>,
        <<"x-rate-limit-ip">> => <<"10:10:60,20:60:120">>,
        <<"x-rate-limit-ip-state">> => <<"5:10:0,8:60:0">>},
    Search = retinue_poe2_trade_http:observe(search, 200, Headers, #{}, 1000),
    Shared = retinue_poe2_trade_http:observe(fetch, 200, Headers, Search, 1000),
    ?assertMatch(#{<<"retry_after_ms">> := 0, <<"windows">> := [
        #{<<"usage">> := 0.5, <<"expires_in_ms">> := 10000},
        #{<<"usage">> := 0.4, <<"expires_in_ms">> := 60000}]},
        retinue_poe2_trade_http:budget(Shared, 1000)),
    ?assertMatch(#{<<"windows">> := [#{<<"usage">> := 0.4, <<"expires_in_ms">> := 50000}]},
        retinue_poe2_trade_http:budget(Shared, 1010)),
    Blocked = retinue_poe2_trade_http:observe(fetch, 429,
        #{<<"retry-after">> => <<"12">>}, #{}, 1000),
    ?assertMatch(#{<<"retry_after_ms">> := 7000, <<"windows">> := []},
        retinue_poe2_trade_http:budget(Blocked, 1005)),
    ?assertMatch(#{<<"retry_after_ms">> := 0, <<"windows">> := []},
        retinue_poe2_trade_http:budget(#{}, 1000)).

league_default_preserves_api_order_test() ->
    Http = fun(get, <<"/api/trade2/data/leagues">>, _, _) ->
        Body = json:encode(#{<<"result">> => [
            #{<<"id">> => <<"Z New League">>, <<"text">> => <<"Z New League">>},
            #{<<"id">> => <<"A Old League">>, <<"text">> => <<"A Old League">>}]}),
        {ok, 200, #{}, iolist_to_binary(Body)}
    end,
    {ok, Server} = retinue_poe2_trade:start_link(#{name => undefined, http => Http}),
    try
        ?assertMatch({ok, #{<<"league">> := <<"Z New League">>}},
                     retinue_poe2_trade:request(Server, #{<<"op">> => <<"trade_leagues">>}))
    after gen_server:stop(Server) end.

service_cache_test() ->
    with_service(fun(Server, Calls, Clock) ->
        Read = fun(Request) ->
            {ok, Data} = retinue_poe2_trade:request(Server, Request),
            ?assertMatch(#{<<"observed_at_ms">> := _, <<"windows">> := _, <<"retry_after_ms">> := _},
                maps:get(<<"rate_budget">>, Data)),
            maps:remove(<<"rate_budget">>, Data)
        end,
        First = Read(item_request()),
        ?assertMatch(#{<<"league">> := <<"Standard">>, <<"leagues">> := [#{<<"id">> := <<"Standard">>}]}, First),
        ?assert(maps:is_key(<<"search_options">>, First)),
        ?assertEqual(3, atomics:get(Calls, 1)),
        ?assertEqual(First, Read(item_request())),
        ?assertEqual(3, atomics:get(Calls, 1)),
        atomics:add(Clock, 1, 61),
        ?assertEqual(First, Read(item_request())),
        ?assertEqual(6, atomics:get(Calls, 1)),
        Result = Read(search_request()),
        ?assertMatch(#{<<"search_id">> := <<"search-id">>, <<"total">> := 25,
                       <<"listings">> := [], <<"next_offset">> := 0}, Result),
        ?assertEqual(7, atomics:get(Calls, 1)),
        ?assertEqual(Result, Read(search_request())),
        ?assertEqual(7, atomics:get(Calls, 1)),
        Page = Read(fetch_request(0)),
        ?assertMatch(#{<<"offset">> := 0, <<"next_offset">> := 10,
                       <<"listings">> := [#{<<"amount">> := 20, <<"currency">> := <<"exalted">>,
                       <<"online">> := true}]}, Page),
        ?assertEqual(Page, Read(fetch_request(0))),
        ?assertEqual(8, atomics:get(Calls, 1))
    end, fun http/4).

reload_does_not_restore_old_compiled_stats_from_active_worker_test() ->
    Parent = self(),
    Http = fun(Method, Path, Headers, Body) ->
        case Path of
            <<"/api/trade2/data/stats">> -> Parent ! {stats, self()}, receive release -> ok end;
            _ -> ok
        end,
        http(Method, Path, Headers, Body)
    end,
    with_service(fun(Server, _, _) ->
        spawn(fun() -> Parent ! {item, retinue_poe2_trade:request(Server, item_request())} end),
        Worker = receive {stats, Pid} -> Pid after 1000 -> error(no_worker) end,
        ok = sys:suspend(Server),
        ok = sys:change_code(Server, retinue_poe2_trade, old, hot_update),
        ok = sys:resume(Server),
        Worker ! release,
        receive {item, Reply} -> ?assertMatch({ok, _}, Reply) after 1000 -> error(no_reply) end,
        Cache = maps:get(cache, sys:get_state(Server)),
        ?assertNot(maps:is_key(stats, Cache)),
        ?assert(maps:is_key(leagues, Cache))
    end, Http).

no_search_on_parse_or_invalid_filter_test() ->
    with_service(fun(Server, Calls, _) ->
        ?assertMatch({error, _}, retinue_poe2_trade:request(Server, #{<<"op">> => <<"trade_item">>, <<"text">> => <<"bad">>})),
        ?assertEqual(0, atomics:get(Calls, 1)),
        ?assertMatch({ok, _}, retinue_poe2_trade:request(Server, item_request())),
        ?assertMatch({error, _}, retinue_poe2_trade:request(Server,
            (search_request())#{<<"filters">> => [#{<<"id">> => <<"invented">>, <<"min">> => 5}]})),
        ?assertEqual(3, atomics:get(Calls, 1))
    end, fun http/4).

pending_fetch_retry_test() ->
    Attempts = atomics:new(1, []),
    HTTP = fun(Method, Path, Headers, Body) ->
        case Path of
            <<"/api/trade2/fetch/", _/binary>> ->
                case atomics:add_get(Attempts, 1, 1) of
                    1 -> {ok, 429, #{<<"retry-after">> => <<"12">>}, <<>>};
                    _ -> http(Method, Path, Headers, Body)
                end;
            _ -> http(Method, Path, Headers, Body)
        end
    end,
    with_service(fun(Server, Calls, Clock) ->
        ?assertMatch({ok, #{<<"listings">> := []}},
            retinue_poe2_trade:request(Server, search_request())),
        ?assertMatch({error, #{<<"reason">> := <<"rate_limited">>, <<"retry_after_seconds">> := 12}},
            retinue_poe2_trade:request(Server, fetch_request(0))),
        ?assertEqual(5, atomics:get(Calls, 1)),
        ?assertMatch({error, #{<<"retry_after_seconds">> := 12}},
            retinue_poe2_trade:request(Server, fetch_request(0))),
        ?assertEqual(5, atomics:get(Calls, 1)),
        atomics:add(Clock, 1, 12),
        ?assertMatch({ok, _}, retinue_poe2_trade:request(Server, fetch_request(0))),
        ?assertEqual(6, atomics:get(Calls, 1))
    end, HTTP).

pagination_refresh_and_retention_test() ->
    with_service(fun(Server, Calls, Clock) ->
        ?assertMatch({error, #{<<"reason">> := <<"search_expired">>}},
            retinue_poe2_trade:request(Server, fetch_request(0))),
        ?assertEqual(0, atomics:get(Calls, 1)),
        {ok, _} = retinue_poe2_trade:request(Server, search_request()),
        lists:foreach(fun({Offset, Next, Id}) ->
            ?assertMatch({ok, #{<<"offset">> := Offset, <<"next_offset">> := Next,
                               <<"listings">> := [#{<<"id">> := Id}]}},
                retinue_poe2_trade:request(Server, fetch_request(Offset)))
        end, [{0, 10, <<"1">>}, {10, 20, <<"11">>}, {20, null, <<"21">>}]),
        ?assertEqual(7, atomics:get(Calls, 1)),
        lists:foreach(fun(Offset) ->
            ?assertMatch({error, _}, retinue_poe2_trade:request(Server, fetch_request(Offset)))
        end, [-1, 1, 30, 10000, <<"0">>]),
        ?assertEqual(7, atomics:get(Calls, 1)),
        {ok, _} = retinue_poe2_trade:request(Server, (search_request())#{<<"refresh">> => true}),
        {ok, _} = retinue_poe2_trade:request(Server, fetch_request(0)),
        ?assertEqual(9, atomics:get(Calls, 1)),
        atomics:add(Clock, 1, 601),
        ?assertMatch({ok, #{<<"offset">> := 0}},
            retinue_poe2_trade:request(Server, fetch_request(0))),
        ?assertEqual(9, atomics:get(Calls, 1))
    end, fun http/4).

cache_restore_never_fetches_and_keeps_completed_pages_test() ->
    with_service(fun(Server, Calls, Clock) ->
        Restore = (search_request())#{<<"op">> => <<"trade_restore">>},
        ?assertMatch({ok, #{<<"results">> := null}}, retinue_poe2_trade:request(Server, Restore)),
        ?assertEqual(0, atomics:get(Calls, 1)),
        {ok, _} = retinue_poe2_trade:request(Server, search_request()),
        {ok, _} = retinue_poe2_trade:request(Server, fetch_request(0)),
        {ok, _} = retinue_poe2_trade:request(Server, fetch_request(10)),
        atomics:add(Clock, 1, 86400),
        {ok, #{<<"results">> := Result}} = retinue_poe2_trade:request(Server, Restore),
        ?assertMatch(#{<<"next_offset">> := 20, <<"listings">> := [#{<<"id">> := <<"1">>}, #{<<"id">> := <<"11">>}]}, Result),
        SameQuery = Restore#{<<"text">> => binary:replace(item(), <<"Doom Shelter">>, <<"Other Name">>)},
        ?assertMatch({ok, #{<<"results">> := Result}}, retinue_poe2_trade:request(Server, SameQuery)),
        ?assertMatch({ok, #{<<"results">> := null}},
            retinue_poe2_trade:request(Server, Restore#{<<"sort">> => <<"desc">>})),
        ?assertMatch({ok, #{<<"results">> := null}},
            retinue_poe2_trade:request(Server, Restore#{<<"sort_by">> => <<"quality">>})),
        ?assertEqual(6, atomics:get(Calls, 1)),
        {ok, _} = retinue_poe2_trade:request(Server, (search_request())#{<<"refresh">> => true}),
        ?assertMatch({ok, #{<<"results">> := #{<<"listings">> := [], <<"next_offset">> := 0}}},
            retinue_poe2_trade:request(Server, Restore)),
        ?assertEqual(10, atomics:get(Calls, 1))
    end, fun http/4).

sort_fetches_only_missing_details_and_does_not_renew_their_age_test() ->
    Parent = self(), Ref = make_ref(),
    HTTP = fun
        (get, <<"/api/trade2/data/leagues">>, _, _) ->
            {ok, 200, #{}, iolist_to_binary(json:encode(#{result =>
                [#{id => L, text => L} || L <- [<<"Standard">>, <<"Hardcore">>]]}))};
        (post, _, _, Body) ->
            #{<<"sort">> := Sort} = json:decode(Body),
            [{Column, _}] = maps:to_list(Sort),
            Ids = case Column of
                <<"price">> -> [<<"a">>, <<"b">>];
                <<"quality">> -> [<<"b">>, <<"c">>, <<"a">>];
                _ -> [<<"c">>, <<"a">>]
            end,
            {ok, 200, #{}, iolist_to_binary(json:encode(#{id => Column, total => length(Ids), result => Ids}))};
        (get, <<"/api/trade2/fetch/", Tail/binary>>, _, _) ->
            [Joined, _] = binary:split(Tail, <<"?">>),
            Ids = binary:split(Joined, <<",">>, [global]),
            Parent ! {Ref, Ids},
            Rows = [#{id => I, item => #{}, listing => #{price => #{amount => 1, currency => <<"exalted">>},
                    account => #{name => <<"fixture">>}}} || I <- lists:reverse(Ids)],
            {ok, 200, #{}, iolist_to_binary(json:encode(#{result => Rows}))};
        (M, P, H, B) -> http(M, P, H, B)
    end,
    with_service(fun(Server, _, Clock) ->
        Check = fun(Column, Refresh, Visible, Requested) ->
            {ok, _} = retinue_poe2_trade:request(Server,
                (search_request())#{<<"sort_by">> => Column, <<"refresh">> => Refresh}),
            {ok, #{<<"listings">> := Rows}} = retinue_poe2_trade:request(Server,
                (fetch_request(0))#{<<"search_id">> => Column}),
            ?assertEqual(Visible, [maps:get(<<"id">>, R) || R <- Rows]),
            ?assertEqual(Requested, receive {Ref, Sent} -> Sent after 0 -> [] end)
        end,
        Check(<<"price">>, false, [<<"a">>, <<"b">>], [<<"a">>, <<"b">>]),
        atomics:add(Clock, 1, 40),
        Check(<<"quality">>, false, [<<"b">>, <<"c">>, <<"a">>], [<<"c">>]),
        Check(<<"indexed">>, false, [<<"c">>, <<"a">>], []),
        atomics:add(Clock, 1, 21),
        Check(<<"ilvl">>, false, [<<"c">>, <<"a">>], [<<"a">>]),
        Check(<<"indexed">>, true, [<<"c">>, <<"a">>], [<<"c">>, <<"a">>]),
        {ok, _} = retinue_poe2_trade:request(Server, (search_request())#{<<"league">> => <<"Hardcore">>}),
        {ok, _} = retinue_poe2_trade:request(Server, (fetch_request(0))#{<<"search_id">> => <<"price">>}),
        ?assertEqual([<<"a">>, <<"b">>], receive {Ref, Sent} -> Sent after 0 -> [] end)
    end, HTTP).

cache_evicts_oldest_completion_not_last_access_test() ->
    with_service(fun(Server, _, _) ->
        Request = fun(N) -> (search_request())#{<<"item_level">> => #{<<"min">> => N}} end,
        Restore = fun(N) -> retinue_poe2_trade:request(Server,
            (Request(N))#{<<"op">> => <<"trade_restore">>}) end,
        {ok, _} = retinue_poe2_trade:request(Server, Request(1)),
        {ok, _} = retinue_poe2_trade:request(Server, fetch_request(0)),
        lists:foreach(fun(N) -> {ok, _} = retinue_poe2_trade:request(Server, Request(N)) end, lists:seq(2, 10)),
        ?assertMatch({ok, #{<<"results">> := #{<<"listings">> := [_]}}}, Restore(1)),
        {ok, _} = retinue_poe2_trade:request(Server, Request(11)),
        ?assertMatch({ok, #{<<"results">> := null}}, Restore(1)),
        ?assertMatch({ok, #{<<"results">> := #{}}}, Restore(2)),
        {ok, _} = retinue_poe2_trade:request(Server, (Request(2))#{<<"refresh">> => true}),
        {ok, _} = retinue_poe2_trade:request(Server, Request(12)),
        ?assertMatch({ok, #{<<"results">> := #{}}}, Restore(2)),
        ?assertMatch({ok, #{<<"results">> := null}}, Restore(3)),
        ?assertEqual(10, map_size(maps:get(results, sys:get_state(Server))))
    end, fun http/4).

cache_restore_does_not_wait_for_an_upstream_request_test() ->
    Parent = self(),
    HTTP = fun(Method, Path, Headers, Body) ->
        case Method =:= post andalso maps:get(<<"sort">>, json:decode(Body), #{}) =:= #{<<"price">> => <<"desc">>} of
            true -> Parent ! {searching, self()}, receive finish -> ok after 2000 -> error(not_released) end;
            false -> ok
        end,
        http(Method, Path, Headers, Body)
    end,
    with_service(fun(Server, Calls, _) ->
        {ok, _} = retinue_poe2_trade:request(Server, search_request()),
        spawn(fun() -> Parent ! {search_done, retinue_poe2_trade:request(Server,
            (search_request())#{<<"sort">> => <<"desc">>})} end),
        Worker = receive {searching, Pid} -> Pid after 1000 -> error(no_worker) end,
        try
            Restore = (search_request())#{<<"op">> => <<"trade_restore">>},
            ?assertMatch({ok, #{<<"results">> := #{}}}, gen_server:call(Server, {request, Restore}, 1000)),
            ?assertEqual(5, atomics:get(Calls, 1))
        after Worker ! finish end,
        receive {search_done, Reply} -> ?assertMatch({ok, _}, Reply) after 1000 -> error(no_reply) end
    end, HTTP).

cache_keeps_first_page_when_pagination_reaches_its_bound_test() ->
    HTTP = fun
        (post, _, _, _) -> {ok, 200, #{}, iolist_to_binary(json:encode(#{
            <<"id">> => <<"search-id">>, <<"total">> => 150,
            <<"result">> => [integer_to_binary(N) || N <- lists:seq(1, 150)]}))};
        (Method, Path, Headers, Body) -> http(Method, Path, Headers, Body)
    end,
    with_service(fun(Server, Calls, _) ->
        {ok, _} = retinue_poe2_trade:request(Server, search_request()),
        lists:foreach(fun(Offset) -> {ok, _} = retinue_poe2_trade:request(Server, fetch_request(Offset)) end,
            lists:seq(0, 80, 10)),
        ?assertEqual(13, atomics:get(Calls, 1)),
        {ok, #{<<"results">> := Restored}} = retinue_poe2_trade:request(Server,
            (search_request())#{<<"op">> => <<"trade_restore">>}),
        ?assertMatch(#{<<"listings">> := [#{<<"id">> := <<"1">>}], <<"next_offset">> := 10}, Restored),
        [#{value := #{pages := Pages}}] = maps:values(maps:get(results, sys:get_state(Server))),
        ?assertEqual(8, map_size(Pages)),
        ?assertEqual(13, atomics:get(Calls, 1))
    end, HTTP).

cache_restore_succeeds_during_network_cooldown_test() ->
    HTTP = fun(Method, Path, Headers, Body) ->
        case Method =:= post andalso maps:get(<<"sort">>, json:decode(Body), #{}) =:= #{<<"price">> => <<"desc">>} of
            true -> {ok, 429, #{<<"retry-after">> => <<"60">>}, <<>>};
            false -> http(Method, Path, Headers, Body)
        end
    end,
    with_service(fun(Server, Calls, _) ->
        {ok, _} = retinue_poe2_trade:request(Server, search_request()),
        {ok, _} = retinue_poe2_trade:request(Server, fetch_request(0)),
        ?assertMatch({error, #{<<"reason">> := <<"rate_limited">>,
                               <<"rate_budget">> := #{<<"retry_after_ms">> := 60000}}},
            retinue_poe2_trade:request(Server, (search_request())#{<<"sort">> => <<"desc">>})),
        ?assertMatch({ok, #{<<"auto_search_allowed">> := false,
                           <<"results">> := #{<<"listings">> := [_]}}},
            retinue_poe2_trade:request(Server, (search_request())#{<<"op">> => <<"trade_restore">>})),
        ?assertEqual(6, atomics:get(Calls, 1))
    end, HTTP).

deleted_page_still_advances_test() ->
    Http = fun(Method, Path, Headers, Body) ->
        case Path of
            <<"/api/trade2/fetch/", _/binary>> -> {ok, 200, #{}, <<"{\"result\":[null]}">>};
            _ -> http(Method, Path, Headers, Body)
        end
    end,
    with_service(fun(Server, _, _) ->
        {ok, _} = retinue_poe2_trade:request(Server, search_request()),
        ?assertMatch({ok, #{<<"next_offset">> := 10, <<"listings">> := []}},
            retinue_poe2_trade:request(Server, fetch_request(0)))
    end, Http).

upstream_errors_test() ->
    lists:foreach(fun({Status, Reason}) ->
        with_service(fun(Server, _, _) ->
            ?assertMatch({error, #{<<"reason">> := Reason, <<"rate_budget">> := #{}}},
                retinue_poe2_trade:request(Server, item_request()))
        end, fun(_, _, _, _) -> {ok, Status, #{}, <<"not JSON">>} end)
    end, [{403, <<"anonymous_trade_unavailable">>}, {500, <<"upstream_unavailable">>},
           {200, <<"invalid_metadata_response">>}, {302, <<"trade_request_rejected">>}]).

session_rates_use_only_verified_leagues_and_unambiguous_names_test() ->
    HTTP = fun
        (get, <<"/api/trade2/data/static">>, _, _) ->
            Entries = [#{<<"id">> => Id, <<"text">> => Text} || {Id, Text} <-
                [{<<"divine">>, <<"Divine Orb">>}, {<<"exalted">>, <<"Exalted Orb">>},
                 {<<"chaos">>, <<"Duplicate">>}, {<<"divine">>, <<"Duplicate">>}]],
            Body = json:encode(#{<<"result">> => [#{<<"entries">> => Entries}]}),
            {ok, 200, #{<<"cache-control">> => <<"max-age=60">>}, iolist_to_binary(Body)};
        (get, <<"/api/trade2/data/leagues">> = Path, H, B) -> http(get, Path, H, B)
    end,
    {ok, Prices} = retinue_poe2_prices:start_link(),
    try
        Feed = {{erlang:system_time(millisecond)},
                #{<<"divine">> => #{<<"exalted">> => [[0, 50, 3]]}}, <<"Standard">>},
        Load = fun(Data) -> sys:replace_state(Prices, fun(_) ->
            {<<"Standard">>, erlang:monotonic_time(second) + 60, Data} end) end,
        Load(Feed),
        with_service(fun(Server, _, _) ->
            Req = fun(R) -> retinue_poe2_trade:request(Server, R) end,
            R = #{<<"op">> => <<"trade_rates">>, <<"league">> => <<"Standard">>,
                  <<"currencies">> => [<<"exalted">>, <<"Divine Orb">>, <<"divine">>,
                                       <<"Exalted Orb">>, <<"Duplicate">>, <<"Unknown">>]},
            Ex = #{<<"currency">> => <<"exalted">>, <<"factor">> => 1.0},
            ExName = Ex#{<<"currency">> => <<"Exalted Orb">>},
            Div = #{<<"currency">> => <<"divine">>, <<"factor">> => 50.0},
            ?assertEqual({ok, #{<<"rates">> => [Ex, Div#{<<"currency">> => <<"Divine Orb">>}, Div, ExName]}}, Req(R)),
            ?assertMatch({error, _}, Req(R#{<<"league">> => <<"Not a league">>})),
            ?assertMatch({error, _}, Req(R#{<<"search_id">> => <<"query">>})),
            ?assertMatch({error, _}, Req(R#{<<"currencies">> => [<<"unknown">>, <<"divine">>]})),
            Load(setelement(3, Feed, <<"Hardcore">>)),
            ?assertEqual({ok, #{<<"rates">> => [Ex, ExName]}}, Req(R)),
            Load(undefined),
            ?assertEqual({ok, #{<<"rates">> => [Ex, ExName]}}, Req(R)),
            ?assertEqual({ok, #{<<"rates">> => [Ex]}}, Req(R#{<<"currencies">> => [<<"exalted">>]}))
        end, HTTP)
    after gen_server:stop(Prices) end.

rates_bypass_active_page_fetch_test() ->
    Parent = self(),
    HTTP = fun
        (get, <<"/api/trade2/fetch/", _/binary>> = Path, Headers, Body) ->
            Parent ! {fetch_waiting, self()},
            receive continue -> http(get, Path, Headers, Body) after 2000 -> {error, test_timeout} end;
        (M, P, H, B) -> http(M, P, H, B)
    end,
    {ok, Prices} = retinue_poe2_prices:start_link(),
    try
        Feed = {{erlang:system_time(millisecond)},
            #{<<"divine">> => #{<<"exalted">> => [[0, 50, 3]]}}, undefined},
        sys:replace_state(Prices, fun(_) -> {<<"Standard">>, erlang:monotonic_time(second) + 60, Feed} end),
        with_service(fun(Server, Calls, _) ->
            {ok, _} = retinue_poe2_trade:request(Server, search_request()),
            spawn_link(fun() -> Parent ! {fetched, retinue_poe2_trade:request(Server, fetch_request(0))} end),
            Worker = receive {fetch_waiting, Pid} -> Pid after 1000 -> error(timeout) end,
            Count = atomics:get(Calls, 1),
            Request = #{<<"op">> => <<"trade_rates">>, <<"search_id">> => <<"search-id">>,
                        <<"currencies">> => [<<"exalted">>, <<"divine">>]},
            ?assertMatch({ok, #{<<"rates">> := [_, #{<<"factor">> := 50.0}]}},
                         retinue_poe2_trade:request(Server, Request)),
            ?assertMatch({error, #{<<"reason">> := <<"invalid_trade_request">>}},
                retinue_poe2_trade:request(Server, Request#{<<"currencies">> => [<<"x">>, <<"x">>]})),
            ?assertEqual(Count, atomics:get(Calls, 1)),
            Worker ! continue,
            receive {fetched, Result} -> ?assertMatch({ok, _}, Result) after 2000 -> error(timeout) end
        end, HTTP)
    after gen_server:stop(Prices) end.

io_does_not_inherit_cached_terms_test() ->
    Parent = self(),
    Http = fun(Method, Path, Headers, Body) ->
        Parent ! {blocked, self()},
        receive continue -> http(Method, Path, Headers, Body) after 2000 -> {error, test_timeout} end
    end,
    with_service(fun(Server, _, _) ->
        sys:replace_state(Server, fun(State = #{cache := Cache}) ->
            State#{cache => Cache#{marker => binary:copy(<<"x">>, 65537)}}
        end),
        Req = #{<<"op">> => <<"trade_leagues">>},
        spawn_link(fun() -> Parent ! {fetched, retinue_poe2_trade:request(Server, Req)} end),
        Worker = receive {blocked, Pid} -> Pid after 1000 -> error(timeout) end,
        {binary, Owned} = process_info(Server, binary),
        {binary, Sent} = process_info(Worker, binary),
        Worker ! continue,
        ?assert(lists:keymember(65537, 2, Owned)),
        ?assertNot(lists:keymember(65537, 2, Sent)),
        receive {fetched, Reply} -> ?assertMatch({ok, _}, Reply) after 2000 -> error(timeout) end
    end, Http).

busy_and_dedup_test() ->
    Parent = self(),
    HTTP = fun(Method, Path, Headers, Body) ->
        Parent ! {http_waiting, self()},
        receive continue -> http(Method, Path, Headers, Body) after 2000 -> {error, test_timeout} end
    end,
    with_service(fun(Server, Calls, _) ->
        Req = #{<<"op">> => <<"trade_leagues">>},
        spawn_link(fun() -> Parent ! {one, retinue_poe2_trade:request(Server, Req)} end),
        Worker = receive {http_waiting, Pid} -> Pid after 1000 -> error(timeout) end,
        spawn_link(fun() -> Parent ! {two, retinue_poe2_trade:request(Server, Req)} end),
        ?assertMatch({error, #{<<"reason">> := <<"trade_busy">>}},
            retinue_poe2_trade:request(Server, item_request())),
        Worker ! continue,
        receive {one, R1} -> ?assertMatch({ok, _}, R1) after 2000 -> error(timeout) end,
        receive {two, R2} -> ?assertMatch({ok, _}, R2) after 2000 -> error(timeout) end,
        ?assertEqual(1, atomics:get(Calls, 1))
    end, HTTP).

metadata_must_revalidate_test() ->
    Attempts = atomics:new(1, []),
    HTTP = fun(Method, Path, Headers, Body) ->
        case atomics:add_get(Attempts, 1, 1) of
            N when N > 3 -> {ok, 503, #{<<"retry-after">> => <<"30">>}, <<>>};
            _ -> http(Method, Path, Headers, Body)
        end
    end,
    with_service(fun(Server, Calls, Clock) ->
        ?assertMatch({ok, _}, retinue_poe2_trade:request(Server, item_request())),
        atomics:add(Clock, 1, 61),
        ?assertMatch({error, #{<<"reason">> := <<"upstream_unavailable">>, <<"retry_after_seconds">> := 30}},
            retinue_poe2_trade:request(Server, search_request())),
        ?assertEqual(4, atomics:get(Calls, 1)),
        ?assertMatch({error, #{<<"reason">> := <<"rate_limited">>}},
            retinue_poe2_trade:request(Server, search_request())),
        ?assertEqual(4, atomics:get(Calls, 1))
    end, HTTP).

no_store_metadata_test() ->
    HTTP = fun(Method, Path, Headers, Body) ->
        {ok, Status, ResponseHeaders, Data} = http(Method, Path, Headers, Body),
        {ok, Status, ResponseHeaders#{<<"cache-control">> => <<"no-store">>}, Data}
    end,
    with_service(fun(Server, Calls, _) ->
        ?assertMatch({ok, _}, retinue_poe2_trade:request(Server, item_request())),
        ?assertMatch({ok, _}, retinue_poe2_trade:request(Server, item_request())),
        ?assertEqual(6, atomics:get(Calls, 1))
    end, HTTP).

magic_base_and_unidentified_test() ->
    with_service(fun(Server, _, _) ->
        Text = <<"Item Class: Helmets\nRarity: Magic\nHealthy Felt Cap of the Fox\n--------\n",
                 "Item Level: 40\n--------\n+82 to maximum Life">>,
        ?assertMatch({ok, #{<<"item">> := #{<<"base">> := <<"Felt Cap">>, <<"name">> := <<>>}}},
            retinue_poe2_trade:request(Server, (item_request())#{<<"text">> => Text}))
    end, fun http/4),
    {ok, Item} = parse(<<"Rarity: Rare\nFelt Cap\n--------\nItem Level: 40\n--------\nUnidentified">>),
    ?assertMatch(#{<<"name">> := <<>>, <<"unidentified">> := true, <<"modifiers">> := []}, Item).

gem_listing_level_test() ->
    Row = #{<<"id">> => <<"gem">>, <<"item">> => #{<<"frameType">> => 4, <<"ilvl">> => 0,
        <<"baseType">> => <<"Tame Beast">>, <<"properties">> => [#{<<"type">> => 5,
            <<"values">> => [[<<"14">>, 0]]}]},
        <<"listing">> => #{<<"price">> => #{<<"amount">> => 1, <<"currency">> => <<"exalted">>},
            <<"account">> => #{<<"name">> => <<"example">>}}},
    ?assertMatch({ok, [#{<<"gem_level">> := 14, <<"item_level">> := 0}]},
        retinue_poe2_trade_query:listings(#{<<"result">> => [Row]})),
    ?assertMatch({ok, [#{<<"gem_level">> := null}]},
        retinue_poe2_trade_query:listings(#{<<"result">> => [Row#{<<"item">> => #{}}]})).

empty_and_deleted_listings_test() ->
    ?assertMatch({ok, #{<<"total">> := 0}, []}, retinue_poe2_trade_query:search_result(
        #{<<"id">> => <<"search-id">>, <<"total">> => 0, <<"result">> => []}, <<"HC League">>)),
    ?assertMatch({ok, []}, retinue_poe2_trade_query:listings(#{<<"result">> => [null, #{}]})),
    ?assertMatch({error, _}, retinue_poe2_trade_query:search_result(
        #{<<"id">> => <<"../escape">>, <<"total">> => 0, <<"result">> => []}, <<"Standard">>)),
    ?assertMatch({error, _}, retinue_poe2_trade_query:listings(#{<<"result">> => lists:duplicate(11, null)})).

unique_variants_are_base_scoped_test() ->
    Http = fun
        (get, <<"/api/trade2/data/items">>, _, _) ->
            Entries = [#{<<"name">> => Name, <<"type">> => Base, <<"flags">> => #{<<"unique">> => true}}
                || {Name, Base} <- [{<<"One">>, <<"Gold Ring">>}, {<<"Two">>, <<"Gold Ring">>},
                                   {<<"Other">>, <<"Gold Amulet">>}]],
            {ok, 200, #{}, iolist_to_binary(json:encode(#{<<"result">> => [#{<<"entries">> => Entries}]}))};
        (Method, Path, Headers, Body) -> http(Method, Path, Headers, Body)
    end,
    with_service(fun(Server, _, _) ->
        Text = <<"Item Class: Rings\nRarity: Unique\nGold Ring\n--------\nUnidentified">>,
        {ok, #{<<"item">> := Item, <<"prediction_available">> := false}} =
            retinue_poe2_trade:request(Server, #{<<"op">> => <<"trade_item">>, <<"text">> => Text}),
        ?assertEqual([<<"One">>, <<"Two">>], maps:get(<<"variants">>, Item)),
        Request = #{<<"league">> => <<"Standard">>},
        ?assertMatch({ok, #{<<"query">> := #{<<"name">> := <<"Two">>}}},
            build(Request#{<<"variant">> => <<"Two">>}, Item, leagues())),
        ?assertMatch({error, _}, build(Request#{<<"variant">> => <<"Other">>}, Item, leagues()))
    end, Http).

market_exchange_test() ->
    Entry = fun(Id) -> #{<<"id">> => Id, <<"text">> => Id} end,
    Offer = fun(Have, Want) ->
        #{<<"exchange">> => #{<<"currency">> => Have, <<"amount">> => 5},
          <<"item">> => #{<<"currency">> => Want, <<"amount">> => 2, <<"stock">> => 8}}
    end,
    Have = [<<"exalted">>, <<"chaos">>],
    Want = [<<"divine">>, <<"annul">>],
    Stock = #{<<"min">> => 5, <<"max">> => 12},
    Http = fun
        (get, <<"/api/trade2/data/static">>, _, _) ->
            Catalog = #{<<"result">> => [#{<<"entries">> => lists:map(Entry, Have ++ Want)}]},
            {ok, 200, #{<<"cache-control">> => <<"max-age=60">>}, iolist_to_binary(json:encode(Catalog))};
        (post, <<"/api/trade2/exchange/poe2/Standard">>, [], Payload) ->
            #{<<"engine">> := <<"new">>, <<"query">> := #{<<"have">> := Have,
              <<"want">> := Want, <<"stock">> := Stock, <<"collapse">> := true,
              <<"status">> := #{<<"option">> := <<"any">>}}} = Body = json:decode(Payload),
            false = maps:is_key(<<"sort">>, Body),
            Seller = #{<<"id">> => <<"offer">>, <<"listing">> => #{
                <<"account">> => #{<<"name">> => <<"Trader">>}, <<"indexed">> => <<"2026-12-11T10:00:00Z">>,
                <<"offers">> => [Offer(<<"divine">>, <<"chaos">>), Offer(<<"exalted">>, <<"divine">>),
                                 Offer(<<"chaos">>, <<"annul">>)]}},
            {ok, 200, #{}, iolist_to_binary(json:encode(#{<<"id">> => <<"abc">>,
                <<"total">> => 1, <<"result">> => #{<<"offer">> => Seller}}))};
        (get, <<"/api/trade2/data/leagues">> = Path, Headers, Body) -> http(get, Path, Headers, Body)
    end,
    with_service(fun(Server, Calls, _) ->
        Req = fun(R) -> retinue_poe2_trade:request(Server, R) end,
        {ok, #{<<"currencies">> := Choices}} = Req(#{<<"op">> => <<"exchange_catalog">>}),
        ?assertEqual(lists:sort(Have ++ Want), [Id || #{<<"id">> := Id} <- Choices]),
        Query = #{<<"op">> => <<"exchange_search">>, <<"league">> => <<"Standard">>,
                  <<"have">> => Have, <<"want">> => Want, <<"stock">> => Stock,
                  <<"collapse">> => true, <<"status">> => <<"any">>},
        lists:foreach(fun(Bad) -> ?assertMatch({error, _}, Req(maps:merge(Query, Bad))) end,
            [#{<<"want">> => Have}, #{<<"have">> => []}, #{<<"want">> => [<<"missing">>]},
             #{<<"want">> => Want ++ Want}, #{<<"status">> => <<"invalid">>},
             #{<<"stock">> => #{<<"min">> => 7, <<"max">> => 6}}]),
        {ok, #{<<"url">> := Url}} = Req(#{<<"op">> => <<"market_link">>, <<"exchange">> => Query}),
        ?assertMatch(<<"https://pathofexile2.com/trade/exchange/poe2/Standard/", _/binary>>, Url),
        Draft = maps:without([<<"op">>, <<"league">>], Query),
        ?assertMatch({ok, #{<<"catalog">> := #{<<"currencies">> := Choices}, <<"exchange">> := Draft}},
            Req(#{<<"op">> => <<"market_link">>, <<"url">> => Url})),
        ?assertEqual(2, atomics:get(Calls, 1)),
        {ok, #{<<"listings">> := Listings}} = Req(Query),
        ?assertMatch([#{<<"currency">> := <<"exalted">>, <<"base">> := <<"divine">>, <<"lot">> := 2},
                      #{<<"currency">> := <<"chaos">>, <<"base">> := <<"annul">>, <<"amount">> := 5}], Listings),
        ?assertMatch({ok, #{<<"listings">> := Listings}}, Req(Query)),
        ?assertEqual(3, atomics:get(Calls, 1))
    end, Http).

exchange_and_restore_test() ->
    Offer = fun(Id, Amount, Lot) ->
        #{<<"id">> => Id, <<"listing">> => #{<<"account">> => #{<<"name">> => <<"Trader">>},
            <<"indexed">> => <<"2026-12-11T10:00:00Z">>,
            <<"offers">> => [#{<<"exchange">> => #{<<"amount">> => Amount, <<"currency">> => <<"exalted">>},
                <<"item">> => #{<<"currency">> => <<"divine">>, <<"amount">> => Lot, <<"stock">> => 18}}]}}
    end,
    Http = fun
        (get, <<"/api/trade2/data/static">>, _, _) ->
            Data = #{<<"result">> => [#{<<"entries">> => [
                #{<<"id">> => <<"divine">>, <<"text">> => <<"Divine Orb">>}]}]},
            {ok, 200, #{<<"cache-control">> => <<"max-age=60">>}, iolist_to_binary(json:encode(Data))};
        (post, <<"/api/trade2/exchange/poe2/Standard">>, [], Payload) ->
            #{<<"engine">> := <<"new">>, <<"query">> := #{<<"have">> := [<<"exalted">>],
                <<"want">> := [<<"divine">>], <<"stock">> := #{<<"min">> := 5}}} = json:decode(Payload),
            Offers = #{<<"a">> => Offer(<<"a">>, 12, 1), <<"b">> => Offer(<<"b">>, 20, 2),
                       <<"c">> => Offer(<<"c">>, 0, 0)},
            {ok, 200, #{}, iolist_to_binary(json:encode(#{<<"id">> => <<"abc">>,
                <<"total">> => 3, <<"result">> => Offers}))};
        (get, <<"/api/trade2/data/leagues">> = Path, Headers, Body) -> http(get, Path, Headers, Body)
    end,
    with_service(fun(Server, Calls, _) ->
        Text = <<"Item Class: Stackable Currency\nRarity: Currency\nDivine Orb\n--------\nStack Size: 5/10">>,
        Base = #{<<"op">> => <<"trade_item">>, <<"text">> => Text, <<"exchange">> => true},
        {ok, #{<<"item">> := Item, <<"prediction_available">> := true}} = retinue_poe2_trade:request(Server, Base),
        ?assertMatch(#{<<"exchange_id">> := <<"divine">>, <<"stack_size">> := 5}, Item),
        Query = Base#{<<"op">> => <<"trade_search">>, <<"league">> => <<"Standard">>,
          <<"status">> => <<"any">>, <<"currency">> => <<"exalted">>,
          <<"filters">> => [#{<<"id">> => <<"stock">>, <<"min">> => 5.0}]},
        ?assertMatch({error, _}, retinue_poe2_trade:request(Server, Query#{<<"currency">> => <<"divine">>})),
        {ok, #{<<"listings">> := Listings, <<"next_offset">> := null}} = retinue_poe2_trade:request(Server, Query),
        ?assertMatch([#{<<"lot">> := 2, <<"stock">> := 18, <<"indexed_at">> := 1796983200},
                      #{<<"lot">> := 1}], Listings),
        ?assertMatch({ok, #{<<"results">> := #{<<"listings">> := Listings}}},
            retinue_poe2_trade:request(Server, Query#{<<"op">> => <<"trade_restore">>})),
        ?assertEqual(3, atomics:get(Calls, 1))
    end, Http).

exchange_names_preserve_ambiguity_test() ->
    Catalog = #{<<"result">> => [#{<<"entries">> =>
        [#{<<"id">> => Id, <<"text">> => <<"Orb">>} || Id <- [<<"x">>, <<"y">>, <<"x">>]]}]},
    ?assertEqual({ok, #{<<"Orb">> => [<<"x">>, <<"y">>]}}, retinue_poe2_exchange:catalog(Catalog)).

with_service(Test, HTTP) ->
    Calls = atomics:new(1, []),
    Clock = atomics:new(1, []),
    atomics:put(Clock, 1, 1700000000),
    Counted = fun(Method, Path, Headers, Body) ->
        atomics:add(Calls, 1, 1), HTTP(Method, Path, Headers, Body)
    end,
    {ok, Server} = retinue_poe2_trade:start_link(#{name => undefined, http => Counted,
        enrich => fun retinue_poe2_trade_profiles:prepare/1,
        clock => fun() -> atomics:get(Clock, 1) end}),
    try Test(Server, Calls, Clock) after gen_server:stop(Server) end.

http(get, <<"/api/trade2/data/", Name/binary>>, Headers, <<>>) ->
    CacheHeaders = #{<<"cache-control">> => <<"public, max-age=60">>, <<"etag">> => <<"v1">>},
    case proplists:get_value(<<"if-none-match">>, Headers) of
        <<"v1">> -> {ok, 304, CacheHeaders, <<>>};
        undefined ->
            Data = case Name of
                <<"leagues">> -> #{<<"result">> => leagues()};
                <<"stats">> -> fixture();
                <<"filters">> -> filter_fixture();
                <<"items">> -> #{<<"result">> => [#{<<"entries">> => [#{<<"type">> => <<"Felt Cap">>},
                    #{<<"type">> => <<"Felt Cap">>, <<"name">> => <<"Goldrim">>, <<"flags">> => #{<<"unique">> => true}},
                    #{<<"type">> => <<"Omen of Amelioration">>}]}]}
            end,
            {ok, 200, CacheHeaders, iolist_to_binary(json:encode(Data))}
    end;
http(post, <<"/api/trade2/search/poe2/Standard">>, [], Body) ->
    #{<<"query">> := _} = json:decode(Body),
    {ok, 200, #{}, iolist_to_binary(json:encode(#{<<"id">> => <<"search-id">>, <<"total">> => 25,
        <<"result">> => [integer_to_binary(N) || N <- lists:seq(1, 25)]}))};
http(get, <<"/api/trade2/fetch/", Tail/binary>>, [], <<>>) ->
    [Ids, _] = binary:split(Tail, <<"?">>),
    [First | _] = Split = binary:split(Ids, <<",">>, [global]),
    true = length(Split) =< 10,
    {ok, 200, #{}, iolist_to_binary(json:encode(#{<<"result">> => [#{<<"id">> => First,
        <<"item">> => #{<<"name">> => <<"Goldrim">>, <<"baseType">> => <<"Felt Cap">>, <<"ilvl">> => 77},
        <<"listing">> => #{<<"indexed">> => <<"2025-02-17T09:15:53Z">>,
            <<"price">> => #{<<"amount">> => 20, <<"currency">> => <<"exalted">>},
            <<"account">> => #{<<"name">> => <<"fixture-account">>, <<"online">> => #{}}}}]}))}.

fixture() ->
    {ok, Bytes} = file:read_file(filename:join([retinue_test:fixtures(), "poe2_trade_stats.json"])),
    json:decode(Bytes).
parse(Text) ->
    {ok, Catalog} = retinue_poe2_trade_item:catalog(fixture()),
    retinue_poe2_trade_item:parse(Text, Catalog).
leagues() -> [#{<<"id">> => <<"Standard">>, <<"text">> => <<"Standard">>}].
item_request() -> #{<<"op">> => <<"trade_item">>, <<"text">> => item()}.
search_request() -> #{<<"op">> => <<"trade_search">>, <<"text">> => item(),
                      <<"league">> => <<"Standard">>, <<"status">> => <<"securable">>,
                      <<"base">> => true, <<"filters">> => []}.
fetch_request(Offset) -> #{<<"op">> => <<"trade_fetch">>, <<"search_id">> => <<"search-id">>,
                          <<"offset">> => Offset}.
item() -> equipment(<<"+82 to maximum Life\nAdds 10 to 20 Physical Damage\n",
    "12.5% reduced Movement Speed\nUnknown future modifier\n+46 to Evasion Rating\n",
    "+10 to maximum Life (implicit)\n+15 to maximum Life (rune)\nBonded: +25 to maximum Life (augment)">>).
equipment(Mods) -> <<"Item Class: Helmets\nRarity: Rare\nDoom Shelter\nFelt Cap\n--------\n",
    "Quality: +20% (augmented)\nEvasion Rating: 125\n--------\nItem Level: 77\n--------\n",
    Mods/binary, "\n--------\nCorrupted">>.
unique() -> <<"Item Class: Helmets\nRarity: Unique\nGoldrim\nFelt Cap\n--------\n",
    "Item Level: 77\n--------\n+31% to all Elemental Resistances">>.

filter_fixture() ->
    {ok, Bytes} = file:read_file(filename:join([retinue_test:fixtures(), "poe2_trade_filters.json"])),
    json:decode(Bytes).

build(Request, Item, Leagues) ->
    {ok, Options} = retinue_poe2_trade_query:options(filter_fixture()),
    retinue_poe2_trade_query:build(Request, Item, Leagues, Options).
