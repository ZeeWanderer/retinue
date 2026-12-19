-module(retinue_poe2_trade_profiles).
-export([ranges/1, prepare/1, valid_recipes/1, configure/2, category/1, base_required/1]).

prepare(Item0) ->
    Category = maps:get(<<"category">>, Item0, category(maps:get(<<"item_class">>, Item0, null))),
    Item = (maps:remove(pseudo_labels, Item0))#{<<"category">> => Category},
    Rows = maps:get(<<"modifiers">>, Item),
    Groups = lists:foldl(fun(Row, Acc) ->
        Key = group(Row),
        Acc#{Key => maps:get(Key, Acc, []) ++ [Row]}
    end, #{}, Rows),
    Ranked = case {maps:get(<<"rarity">>, Item), Category} of
        {<<"Unique">>, _} -> [];
        {_, <<"map", _/binary>>} -> [];
        _ -> [{group(Row), score(Group, Category)} || Row <- Rows,
            Group <- [maps:get(group(Row), Groups)], hd(Group) =:= Row,
            rankable(Group)]
    end,
    {Properties, PropertyRows} = retinue_poe2_trade_properties:extract(Item),
    PropertyIds = [maps:get(<<"id">>, Row) || Row <- PropertyRows],
    {Totals, Combined} = retinue_poe2_pseudo:derive(Item, maps:get(pseudo_labels, Item0, #{})),
    PropertyGroups = maps:filter(fun(_, Targets) -> Targets =/= [] end, maps:map(fun(_, Group) ->
        case maps:get(<<"rarity">>, Item) =/= <<"Unique">> andalso
             lists:all(fun(Row) -> maps:get(<<"supported">>, Row, false) andalso
                 maps:get(<<"section">>, Row) =/= <<"fractured">> end, Group) of
            true -> lists:usort([Id || Row <- Group, Id <- retinue_poe2_trade_properties:targets(Row),
                                      lists:member(Id, PropertyIds)]);
            false -> []
        end
    end, Groups)),
    %% Scores belong to affixes, but consumption belongs to individual lines.
    %% Keep an unrelated stat from the same hybrid affix eligible for selection.
    %% Keep individual filters behind Show Hidden Mods, but not placeholders
    %% whose only searchable representation is the derived count.
    Sources = [mark_merged(R, PropertyGroups, Combined) || R <- Rows,
                  maps:get(<<"supported">>, R, false) orelse
                  not maps:is_key(maps:get(<<"key">>, R), Combined)],
    Derived = PropertyRows ++ Totals,
    Scores = lists:foldl(fun(R, Acc) ->
        case maps:find(group(R), Acc) of
            error -> Acc;
            {ok, Score} ->
                lists:foldl(fun(Id, A) -> A#{Id => max(Score, maps:get(Id, A, Score))} end,
                            Acc, maps:get(<<"merged_into">>, R, []))
        end
    end, maps:from_list(Ranked), Sources),
    Visible = maps:from_keys([group(R) || R <- Sources, not maps:get(<<"hidden">>, R, false)], true),
    Order = [group(R) || R <- Derived, not maps:get(<<"hidden">>, R, false)] ++
            [K || {K, _} <- Ranked, maps:is_key(K, Visible)],
    Candidates = [{-Score, K} || K <- Order, {ok, Score} <- [maps:find(K, Scores)], Score >= 3],
    Selected = [Key || {_, Key} <- lists:sublist(lists:keysort(1, Candidates), 4)],
    Prepared = [prepare_row(R, Selected, Scores, Category) || R <- Derived ++ Sources],
    Kind = profile_category(Item),
    Profiles = case Kind of
        base -> [<<"bases">>, <<"nomods">>, <<"fuzzy">>];
        nonunique -> [<<"nomods">>, <<"fuzzy">>];
        _ -> [<<"allmods">>, <<"fuzzy">>]
    end,
    Item#{<<"properties">> => Properties, <<"profile_category">> => atom_to_binary(Kind),
          <<"modifiers">> => retinue_poe2_trade_item:merge_modifiers(Prepared), <<"profiles">> => Profiles,
          <<"auto_search">> => auto_search(Item),
          <<"default_profile">> => hd(Profiles), <<"base_required">> => base_required(Item)}.

mark_merged(Row, PropertyGroups, Combined) ->
    Props = maps:get(group(Row), PropertyGroups, []),
    Targets = [T || T <- retinue_poe2_trade_properties:targets(Row), lists:member(T, Props)]
              ++ maps:get(maps:get(<<"key">>, Row), Combined, []),
    case Targets of
        [] -> Row;
        _ -> Row#{<<"merged_into">> => Targets, <<"hidden">> => true}
    end.

prepare_row(Row, Selected, Scores, Category) ->
    Supported = maps:get(<<"supported">>, Row, false),
    Required = maps:get(<<"selected">>, Row, false) orelse default_filter(Row, Category),
    Visible = Supported andalso not maps:get(<<"hidden">>, Row, false),
    Base = lists:member(maps:get(<<"section">>, Row), [<<"implicit">>, <<"fractured">>, <<"skill">>]),
    Quick = (Supported andalso Required) orelse (Visible andalso lists:member(group(Row), Selected)),
    Exact = case Row of
        #{<<"section">> := <<"property">>} -> Quick;
        #{<<"id">> := <<"pseudo.pseudo_number_of_", _/binary>>} -> false;
        _ -> Visible
    end,
    Row1 = Row#{<<"quick_selected">> => Quick,
                <<"exact_selected">> => Exact orelse (Supported andalso Required),
                <<"base_selected">> => Supported andalso (Required orelse Base)},
    case maps:find(group(Row), Scores) of
        {ok, Score} -> Row1#{<<"ranking_score">> => Score};
        error -> Row1
    end.

default_filter(#{<<"section">> := <<"implicit">>}, <<"map", _/binary>>) -> true;
default_filter(#{<<"id">> := <<"pseudo.pseudo_number_of_affix_mods">>}, <<"map.waystone">>) -> true;
default_filter(#{<<"decorator">> := #{<<"affix">> := <<"Suffix">>}}, <<"map.tablet">>) -> true;
default_filter(#{<<"section">> := <<"skill">>, <<"min">> := Level}, Category) ->
    Category =:= <<"accessory.amulet">> orelse (is_number(Level) andalso Level >= 19);
default_filter(#{<<"id">> := Id}, _) ->
    lists:member(Id, [<<"implicit.stat_1980802737">>, <<"implicit.stat_1028592286">>,
        <<"implicit.stat_2321178454">>, <<"implicit.stat_3885405204">>,
        <<"implicit.stat_1541903247">>, <<"implicit.stat_1967051901">>,
        <<"implicit.stat_1978899297">>, <<"implicit.stat_3981240776">>,
        <<"implicit.stat_2250533757">>]);
default_filter(_, _) -> false.

auto_search(Item) ->
    Equipment = case maps:get(<<"category">>, Item, null) of
        Category when is_binary(Category) ->
            lists:any(fun(Prefix) -> string:prefix(Category, Prefix) =/= nomatch end,
                [<<"weapon">>, <<"armour">>, <<"accessory">>, <<"jewel">>, <<"map">>]);
        _ -> true
    end,
    Rarity = maps:get(<<"rarity">>, Item),
    not maps:is_key(<<"trade_unavailable">>, Item) andalso
        not (Rarity =:= <<"Unique">> andalso maps:get(<<"unidentified">>, Item, false)) andalso
        (not Equipment orelse Rarity =:= <<"Unique">> orelse Rarity =:= <<"Gem">> orelse
         Rarity =:= <<"Currency">> orelse profile_category(Item) =:= base).

group(#{<<"decorator">> := #{<<"group">> := Group}, <<"section">> := Section}) -> {Section, Group};
group(#{<<"key">> := Key}) -> Key.

rankable(Rows) ->
    lists:all(fun(Row) ->
        maps:get(<<"supported">>, Row, false) andalso
        lists:member(maps:get(<<"section">>, Row), [<<"explicit">>, <<"desecrated">>, <<"crafted">>])
    end, Rows).

score([First | _] = Rows, Category) ->
    Tier = case maps:get(<<"tier_info">>, First, #{}) of
        #{<<"current">> := Current, <<"count">> := Count, <<"max">> := Max}
          when Count >= Current, Current >= Max, Max > 0 -> (Count - Current + 1) / (Count - Max + 1) * 2;
        _ -> 1
    end,
    Tags = maps:get(<<"tags">>, maps:get(<<"decorator">>, First, #{}), []),
    Weights = weights(Category),
    Ranked = lists:reverse(lists:sort([maps:get(Tag, Weights, 0) || Tag <- Tags])),
    TagScore = lists:sum([W * Factor || {W, Factor} <- lists:zip(
        lists:sublist(Ranked, 3), lists:sublist([0.75, 0.5, 0.25], min(length(Ranked), 3)))]),
    Single = case Ranked of [W] when W >= 2 -> 0.5; _ -> 0 end,
    Rolls = lists:flatmap(fun(R) -> maps:get(<<"magnitudes">>, R, []) end, Rows),
    Bonuses = lists:sum([bonus(Id) || R <- Rows, [Id | _] <- [maps:get(<<"internal_ids">>, R, [])]]),
    Tier + TagScore + Single + roll_score(Rolls) + Bonuses.

roll_score([]) -> 0;
roll_score(Rolls) ->
    {Value, Min, Max} = lists:foldl(fun(#{<<"value">> := V, <<"min">> := L, <<"max">> := H}, {A, B, C}) ->
        {A + V, B + L, C + H}
    end, {0, 0, 0}, Rolls),
    case Min == Max of true -> 0.25; false -> 0.5 * (Value - Min) / (Max - Min) end.

bonus(Id) when Id =:= <<"melee_skill_gem_level_+">>; Id =:= <<"projectile_skill_gem_level_+">>;
               Id =:= <<"trap_skill_gem_level_+">>; Id =:= <<"local_spirit">> -> 3;
bonus(Id) when Id =:= <<"local_spirit_+%">>; Id =:= <<"local_jewel_display_radius_change">>;
               Id =:= <<"base_item_found_rarity_+%">> -> 2;
bonus(Id) when Id =:= <<"local_energy_shield">>; Id =:= <<"local_energy_shield_+%">> -> 0.5;
bonus(<<"base_life_regeneration_rate_per_minute">>) -> -2;
bonus(_) -> 0.

profile_category(Item) ->
    Blocked = lists:any(fun(#{<<"text">> := Text}) ->
        lists:member(Text, [<<"Corrupted">>, <<"Twice Corrupted">>, <<"Mirrored">>,
                           <<"Unmodifiable">>, <<"Sanctified">>])
    end, maps:get(<<"conditions">>, Item, [])),
    Fractured = lists:any(fun(R) -> maps:get(<<"section">>, R) =:= <<"fractured">> end,
                           maps:get(<<"modifiers">>, Item)) orelse
                lists:member(#{<<"text">> => <<"Fractured Item">>}, maps:get(<<"properties">>, Item, [])),
    Base = maps:get(<<"rarity">>, Item) =:= <<"Normal">> orelse Fractured orelse
           high_quality(Item) orelse extra_sockets(Item),
    case {Blocked, Base, maps:get(<<"rarity">>, Item), maps:get(<<"category">>, Item)} of
        {false, true, _, _} -> base;
        {_, _, _, <<"flask", _/binary>>} -> 'relic-flask';
        {_, _, _, <<"sanctum.relic">>} -> 'relic-flask';
        {_, _, <<"Unique">>, _} -> unique;
        {true, _, _, Category} when Category =/= <<"map.waystone">> -> unmodifiable;
        _ -> nonunique
    end.

extra_sockets(Item) ->
    Category = maps:get(<<"category">>, Item, null),
    Maximum = case {maps:get(<<"name">>, Item), Category} of
        {<<"Darkness Enthroned">>, _} -> 2;
        {<<"Mahuxotl's Machination">>, _} -> 2;
        {<<"Morior Invictus">>, _} -> 4;
        {_, <<"armour.chest">>} -> 2;
        {_, <<"armour.quiver">>} -> 0;
        {_, <<"armour", _/binary>>} -> 1;
        {_, <<"weapon", _/binary>>} ->
            case lists:member(Category, [<<"weapon.bow">>, <<"weapon.staff">>, <<"weapon.twosword">>,
                    <<"weapon.twoaxe">>, <<"weapon.twomace">>, <<"weapon.warstaff">>,
                    <<"weapon.talisman">>, <<"weapon.rod">>, <<"weapon.crossbow">>]) of
                true -> 2;
                false -> 1
            end;
        _ -> 0
    end,
    lists:any(fun
        (#{<<"text">> := <<"Sockets: ", Sockets/binary>>}) ->
            Tokens = string:lexemes(Sockets, " -"),
            Tokens =/= [] andalso lists:all(fun(T) -> T =:= <<"S">> end, Tokens) andalso
                length(Tokens) > Maximum;
        (_) -> false
    end, maps:get(<<"properties">>, Item, [])).

high_quality(Item) ->
    Maximum = case [N || #{<<"section">> := <<"implicit">>,
        <<"internal_ids">> := [<<"local_maximum_quality_is_%">>], <<"min">> := N}
        <- maps:get(<<"modifiers">>, Item), is_number(N)] of
        [N | _] -> N;
        _ -> 20
    end,
    lists:any(fun(#{<<"text">> := Text}) ->
        case re:run(Text, <<"^Quality: \\+?([0-9]+)%">>, [{capture, [1], binary}]) of
            {match, [Value]} -> binary_to_integer(Value) > Maximum;
            _ -> false
        end
    end, maps:get(<<"properties">>, Item, [])).

base_required(Item) ->
    lists:member(maps:get(<<"rarity">>, Item), [<<"Unique">>, <<"Gem">>, <<"Currency">>, <<"Quest">>])
    orelse case maps:get(<<"category">>, Item, null) of
        <<"map", _/binary>> -> true;
        <<"flask", _/binary>> -> true;
        <<"sanctum.relic">> -> true;
        _ -> false
    end.

category(Class) ->
    Classes = [{<<"Amulet">>, <<"accessory.amulet">>}, {<<"Belt">>, <<"accessory.belt">>},
        {<<"Ring">>, <<"accessory.ring">>}, {<<"Body Armour">>, <<"armour.chest">>},
        {<<"Boots">>, <<"armour.boots">>}, {<<"Gloves">>, <<"armour.gloves">>},
        {<<"Helmet">>, <<"armour.helmet">>}, {<<"Shield">>, <<"armour.shield">>},
        {<<"Buckler">>, <<"armour.buckler">>}, {<<"Focus">>, <<"armour.focus">>},
        {<<"Quiver">>, <<"armour.quiver">>}, {<<"Jewel">>, <<"jewel">>},
        {<<"Bow">>, <<"weapon.bow">>}, {<<"Claw">>, <<"weapon.claw">>},
        {<<"Crossbow">>, <<"weapon.crossbow">>}, {<<"Dagger">>, <<"weapon.dagger">>},
        {<<"Flail">>, <<"weapon.flail">>}, {<<"Spear">>, <<"weapon.spear">>},
        {<<"One Hand Axe">>, <<"weapon.oneaxe">>}, {<<"One Hand Mace">>, <<"weapon.onemace">>},
        {<<"One Hand Sword">>, <<"weapon.onesword">>}, {<<"Two Hand Axe">>, <<"weapon.twoaxe">>},
        {<<"Two Hand Mace">>, <<"weapon.twomace">>}, {<<"Two Hand Sword">>, <<"weapon.twosword">>},
        {<<"Sceptre">>, <<"weapon.sceptre">>}, {<<"Wand">>, <<"weapon.wand">>},
        {<<"Staff">>, <<"weapon.staff">>}, {<<"Warstaff">>, <<"weapon.warstaff">>},
        {<<"Talisman">>, <<"weapon.talisman">>}, {<<"FishingRod">>, <<"weapon.rod">>},
        {<<"LifeFlask">>, <<"flask.life">>}, {<<"ManaFlask">>, <<"flask.mana">>},
        {<<"Charm">>, <<"flask.charm">>},
        {<<"UtilityFlask">>, <<"flask">>}, {<<"Relic">>, <<"sanctum.relic">>},
        {<<"Map">>, <<"map.waystone">>}, {<<"Waystone">>, <<"map.waystone">>},
        {<<"TowerAugmentation">>, <<"map.tablet">>}, {<<"Tablet">>, <<"map.tablet">>},
        {<<"Active Skill Gem">>, <<"gem.activegem">>}, {<<"Meta Skill Gem">>, <<"gem.activegem">>},
        {<<"Support Skill Gem">>, <<"gem.supportgem">>}],
    Aliases = [{<<Name/binary, "s">>, Value} || {Name, Value} <- Classes] ++ [
        {<<"Body Armours">>, <<"armour.chest">>}, {<<"Foci">>, <<"armour.focus">>},
        {<<"Staves">>, <<"weapon.staff">>}, {<<"Warstaves">>, <<"weapon.warstaff">>},
        {<<"Life Flasks">>, <<"flask.life">>}, {<<"Mana Flasks">>, <<"flask.mana">>},
        {<<"Skill Gems">>, <<"gem.activegem">>},
        {<<"Support Gems">>, <<"gem.supportgem">>}],
    proplists:get_value(Class, Classes ++ Aliases, null).

weights(Category) ->
    Group = case Category of
        <<"accessory.amulet">> -> [{<<"Gem">>,3},{<<"Damage">>,3},{<<"Critical">>,2},{<<"Resistance">>,2},
            {<<"Defences">>,2},{<<"Attribute">>,1},{<<"Mana">>,-1}];
        <<"accessory.ring">> -> [{<<"Resistance">>,3},{<<"Life">>,3},{<<"Attribute">>,2},{<<"Critical">>,2},
            {<<"Damage">>,2},{<<"Speed">>,1},{<<"Mana">>,-1},{<<"Minion">>,-2}];
        <<"armour.boots">> -> [{<<"Speed">>,3},{<<"Resistance">>,2},{<<"Life">>,2},{<<"Defences">>,2},
            {<<"Attribute">>,1},{<<"Mana">>,-1},{<<"Minion">>,-2},{<<"Caster">>,-2}];
        <<"armour.gloves">> -> [{<<"Damage">>,3},{<<"Attack">>,3},{<<"Elemental">>,2},{<<"Critical">>,2},
            {<<"Speed">>,2},{<<"Life">>,1},{<<"Resistance">>,1},{<<"Defences">>,1},{<<"Mana">>,-1},{<<"Minion">>,-2}];
        <<"armour.quiver">> -> [{<<"Damage">>,3},{<<"Critical">>,3},{<<"Attack">>,2},{<<"Elemental">>,2},
            {<<"Speed">>,2},{<<"Life">>,2},{<<"Resistance">>,1},{<<"Mana">>,-1},{<<"Minion">>,-2}];
        <<"jewel", _/binary>> -> [{<<"Damage">>,3},{<<"Critical">>,3},{<<"Resistance">>,2},{<<"Life">>,2},
            {<<"Attribute">>,2},{<<"Attack">>,1},{<<"Speed">>,1},{<<"Mana">>,-1},{<<"Minion">>,-1}];
        <<"weapon.sceptre">> -> [{<<"Minion">>,3},{<<"Aura">>,3},{<<"Damage">>,2},{<<"Resistance">>,2},
            {<<"Attribute">>,1},{<<"Mana">>,-1},{<<"Attack">>,-2}];
        C when C =:= <<"armour.shield">>; C =:= <<"armour.buckler">> ->
            [{<<"Defences">>,3},{<<"Resistance">>,3},{<<"Life">>,2},{<<"Attribute">>,2},
             {<<"Mana">>,1},{<<"Critical">>,-1},{<<"Attack">>,-1},{<<"Minion">>,-2}];
        C when C =:= <<"armour.focus">>; C =:= <<"weapon.dagger">>; C =:= <<"weapon.rod">>;
               C =:= <<"weapon.staff">>; C =:= <<"weapon.wand">>; C =:= <<"weapon.warstaff">> ->
            [{<<"Caster">>,3},{<<"Critical">>,3},{<<"Elemental">>,2},{<<"Life">>,1},
             {<<"Defences">>,1},{<<"Mana">>,-1},{<<"Attack">>,-2},{<<"Minion">>,-2}];
        <<"weapon.", _/binary>> -> [{<<"Damage">>,3},{<<"Critical">>,3},{<<"Attack">>,2},{<<"Elemental">>,2},
            {<<"Physical">>,2},{<<"Caster">>,2},{<<"Speed">>,2},{<<"Life">>,1},{<<"Mana">>,-1},
            {<<"Defences">>,-1},{<<"Minion">>,-2}];
        C when C =:= <<"accessory.belt">>; C =:= <<"armour.chest">>; C =:= <<"armour.helmet">>; C =:= <<"flask">> ->
            [{<<"Resistance">>,3},{<<"Attribute">>,2},{<<"Life">>,2},{<<"Defences">>,2},
             {<<"Mana">>,-1},{<<"Critical">>,-1},{<<"Minion">>,-2}];
        _ -> []
    end,
    maps:from_list(Group).

valid_recipes(Recipes) when is_list(Recipes), length(Recipes) =< 8 ->
    lists:all(fun
        (#{<<"id">> := Id, <<"lower">> := Lo, <<"upper">> := Hi, <<"sections">> := Types})
          when is_integer(Id), Id > 0, Id =< 16#ffffffff, is_integer(Lo), is_integer(Hi),
               Lo >= -50, Lo < 50, Hi =< 50, Hi > -50, Lo =< Hi, is_list(Types), length(Types) =< 10 ->
            (Types -- [<<"explicit">>, <<"implicit">>, <<"pseudo">>, <<"fractured">>,
                      <<"desecrated">>, <<"crafted">>, <<"enchant">>, <<"augment">>,
                      <<"skill">>, <<"sanctum">>]) =:= [];
        (_) -> false
    end, Recipes) andalso length(lists:usort([maps:get(<<"id">>, R) || R <- Recipes])) =:= length(Recipes);
valid_recipes(_) -> false.

configure(Item, []) -> Item;
configure(#{<<"modifiers">> := Rows, <<"profile_category">> := _} = Item, Recipes) ->
    %% Project onto the final merged row order. Profile changes are local,
    %% but bounds and selection rules have the same owner as built-in profiles.
    Category = maps:get(<<"category">>, Item, null),
    Item#{<<"custom_profiles">> => [
        #{<<"id">> => Id, <<"rows">> => [
            #{<<"enabled">> => custom_selected(R, Types, Category),
              <<"bounds">> => bounds(R, Lo, Hi)} || R <- Rows]}
        || #{<<"id">> := Id, <<"lower">> := Lo, <<"upper">> := Hi, <<"sections">> := Types} <- Recipes]};
configure(Item, _) -> Item.

custom_selected(#{<<"supported">> := true, <<"section">> := Section} = R, Types, Category) ->
    Ranked = maps:get(<<"quick_selected">>, R, false),
    maps:get(<<"selected">>, R, false) orelse default_filter(R, Category) orelse
        case Section of
            <<"property">> -> Ranked andalso lists:any(fun(T) -> lists:member(T, Types) end,
                                 [<<"explicit">>, <<"fractured">>, <<"desecrated">>]);
            <<"pseudo">> -> Ranked andalso lists:member(Section, Types);
            _ -> lists:member(Section, Types)
        end;
custom_selected(_, _, _) -> false.

ranges(Row) ->
    #{<<"allmods">> => bounds(Row, 0, 50), <<"fuzzy">> => bounds(Row, -10, 50)}.

bounds(#{<<"supported">> := true, <<"id">> := Id, <<"min">> := Value,
         <<"section">> := <<"property">>}, Lo, Hi) when is_number(Value) ->
    case Id of
        <<"property.gem_sockets">> -> #{<<"min">> => Value, <<"max">> => Value};
        <<"property.quality">> -> #{<<"min">> => Value};
        _ ->
            case Id =:= <<"property.gem_level">> orelse retinue_poe2_trade_properties:filter(Id) =/= undefined of
                false -> #{};
                true ->
                    Unit = case Value == trunc(Value) of true -> 1; false -> 100 end,
                    endpoints(Lo, Hi, false, fun(Key, N) ->
                        X = Value * Unit + abs(Value) * Unit * N / 100,
                        Rounded = case Key of <<"min">> -> floor(X); <<"max">> -> ceil(X) end,
                        case {N, Unit} of
                            {0, _} -> Value;
                            {_, 1} -> Rounded;
                            _ -> Rounded / Unit
                        end
                    end)
            end
    end;
bounds(#{<<"supported">> := true, <<"id">> := Id, <<"min">> := Value} = Row, Lo, Hi)
  when is_binary(Id), is_number(Value), Value /= 0 ->
    Rolls = maps:get(<<"magnitudes">>, Row, []),
    Fixed = Rolls =/= [] andalso lists:all(fun
        (#{<<"min">> := Min, <<"max">> := Max}) -> Min == Max;
        (_) -> false
    end, Rolls),
    endpoints(Lo, Hi, inverse(Id, Value), fun(_, N) ->
        Bound = case Fixed of true -> Value; false -> Value + abs(Value) * N / 100 end,
        round_modifier(Bound, Value)
    end);
bounds(_, _, _) -> #{}.

%% -50 and +50 are the open ends of the profile range control.
endpoints(Lo, Hi, true, F) -> endpoints(-Hi, -Lo, false, F);
endpoints(Lo, Hi, false, F) ->
    maps:from_list([{K, F(K, N)} || {K, N} <- [{<<"min">>, Lo}, {<<"max">>, Hi}], abs(N) < 50]).

round_modifier(Bound, Value) when trunc(Value) == Value -> floor(Bound + 0.5);
round_modifier(Bound, _) -> floor(Bound * 100 + 0.5) / 100.

inverse(Id, Value) ->
    lists:member(Id, [
        <<"explicit.stat_2448633171">>, <<"explicit.stat_1692879867">>,
        <<"explicit.stat_388617051">>, <<"sanctum.stat_3096446459">>,
        <<"enchant.stat_3639275092">>, <<"explicit.stat_3639275092">>,
        <<"explicit.stat_2590797182">>, <<"implicit.stat_2590797182">>,
        <<"rune.stat_2590797182">>, <<"explicit.stat_2267564181">>,
        <<"sanctum.stat_3554921410">>, <<"explicit.stat_2282052746">>,
        <<"explicit.stat_1345835998">>, <<"explicit.stat_1228222525">>,
        <<"explicit.stat_2905515354">>, <<"rune.stat_2905515354">>,
        <<"explicit.stat_3694078435">>, <<"explicit.stat_1224838456">>
    ]) orelse (Value < 0 andalso lists:member(Id, [
        <<"explicit.stat_1389754388">>, <<"implicit.stat_1389754388">>,
        <<"explicit.stat_1181501418">>, <<"implicit.stat_1181501418">>,
        <<"enchant.stat_3917489142">>, <<"implicit.stat_3917489142">>,
        <<"explicit.stat_3917489142">>, <<"pseudo.pseudo_increased_item_found_rarity">>,
        <<"enchant.stat_924253255">>, <<"implicit.stat_924253255">>,
        <<"explicit.stat_924253255">>, <<"explicit.stat_2580617872">>,
        <<"explicit.stat_3441651621">>
    ])) orelse (Value > 0 andalso Id =:= <<"explicit.stat_2146799605">>).
