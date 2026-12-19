-module(retinue_poe2_pseudo).
-export([labels/1, derive/2]).

%% Only expose numeric criteria present in this trade catalog. The clipboard
%% matcher must never consider these templates as individual item modifiers.
labels(Catalog) ->
    Options = lists:foldl(fun(#{id := Id} = Stat, A) ->
        A#{Id => [Stat | maps:get(Id, A, [])]}
    end, #{}, maps:get(pseudo, Catalog, [])),
    maps:filtermap(fun
        (_, [#{label := Label, count := 1, selectable := true}]) -> {true, Label};
        (_, _) -> false
    end, Options).

derive(_, Labels) when map_size(Labels) =:= 0 -> {[], #{}};
derive(#{<<"modifiers">> := Rows, <<"rarity">> := Rarity} = Item, Labels) ->
    Inputs = lists:foldl(fun ingredient/2, #{}, Rows),
    {_, Results, Merged} = lists:foldl(fun(Rule, State) -> apply_rule(Rule, Labels, State) end,
                                        {Inputs, [], #{}}, rules(Rarity)),
    Totals = [R || R <- lists:reverse(Results),
                   not maps:get(<<"hidden">>, R, false) orelse
                   maps:is_key(maps:get(<<"key">>, R), Merged)],
    {Slots, SlotSources} = unrevealed(Rows, Labels),
    {Totals ++ Slots ++ affixes(Item, Labels), maps:merge(Merged, SlotSources)}.

%% These are known occupied slots, not rolls. Their counts remain useful
%% even when an unrelated affix cannot be classified for open-slot filters.
unrevealed(Rows, Labels) ->
    Slots = [{Key, Kind} || #{<<"section">> := <<"desecrated">>, <<"text">> := T,
                             <<"key">> := Key} <- Rows,
                            Kind <- [retinue_poe2_trade_item:unrevealed(T)], Kind =/= undefined],
    Prefix = [K || {K, <<"Prefix">>} <- Slots],
    Suffix = [K || {K, <<"Suffix">>} <- Slots],
    Total = id(number_of_unrevealed_mods),
    Combine = Prefix =/= [] andalso Suffix =/= [] andalso maps:is_key(Total, Labels),
    Groups = [{id(number_of_unrevealed_prefix_mods), Prefix, Combine},
              {id(number_of_unrevealed_suffix_mods), Suffix, Combine}] ++
             [{Total, Prefix ++ Suffix, false} || Combine],
    Available = [{Id, Keys, Hide} || {Id, Keys, Hide} <- Groups, Keys =/= [], maps:is_key(Id, Labels)],
    Filters = [row(Id, #{<<"value">> => length(Keys), <<"min">> => 1, <<"max">> => length(Keys)},
                   Hide, Labels) || {Id, Keys, Hide} <- Available],
    Sources = maps:from_list([{Key, [Id]} || {Id, Keys, false} <- Available, Key <- Keys]),
    {Filters, Sources}.

ingredient(#{<<"supported">> := true, <<"section">> := Section, <<"key">> := Key,
             <<"internal_ids">> := [Stat], <<"magnitudes">> := [Roll]}, Acc)
  when Section =/= <<"fractured">>, Section =/= <<"sanctum">> ->
    Acc#{Stat => [{Roll, [Key]} | maps:get(Stat, Acc, [])]};
ingredient(_, Acc) -> Acc.

%% Rules are ordered: a subtotal can feed several later criteria even if its
%% own filter isn't offered. A count gate only applies when that input exists.
rules(Rarity) ->
    All = {<<"additional_all_attributes">>, 1, 2},
    SD = <<"additional_strength_and_dexterity">>,
    SI = <<"additional_strength_and_intelligence">>,
    DI = <<"additional_dexterity_and_intelligence">>,
    [{total_strength, hidden, [<<"additional_strength">>, SD, SI, All]},
     {total_dexterity, hidden, [<<"additional_dexterity">>, SD, DI, All]},
     {total_intelligence, hidden, [<<"additional_intelligence">>, SI, DI, All]},
     {total_attributes, visible, [total_strength, total_dexterity, total_intelligence]},
     {total_life, visible, [<<"base_maximum_life">>, {total_strength, 2, 2}]},
     {total_mana, visible, [<<"base_maximum_mana">>, {total_intelligence, 2, 2}]},
     resistance(total_fire_resistance, <<"fire">>),
     resistance(total_cold_resistance, <<"cold">>),
     resistance(total_lightning_resistance, <<"lightning">>),
     {total_elemental_resistance, visible,
      [total_fire_resistance, total_cold_resistance, total_lightning_resistance]},
     {total_chaos_resistance, visible, [<<"base_chaos_damage_resistance_%">>,
        <<"fire_and_chaos_damage_resistance_%">>, <<"cold_and_chaos_damage_resistance_%">>,
        <<"lightning_and_chaos_damage_resistance_%">>]}] ++
    case Rarity of
        <<"Unique">> -> [];
        _ -> [{increased_movement_speed, visible, [<<"base_movement_velocity_+%">>]}]
    end.

resistance(Name, Element) ->
    {Name, hidden, [<<"base_", Element/binary, "_damage_resistance_%">>,
                    {<<"base_resist_all_elements_%">>, 1, 2},
                    <<Element/binary, "_and_chaos_damage_resistance_%">>]}.

apply_rule({Name, Visibility, Sources}, Labels, {Inputs, Rows, Merged} = State) ->
    Parts = lists:flatmap(fun(Source) ->
        {Stat, Scale, Required} = case Source of
            {_, _, _} -> Source;
            _ -> {Source, 1, 1}
        end,
        [{Roll, Keys, Scale, Required} || {Roll, Keys} <- maps:get(Stat, Inputs, [])]
    end, Sources),
    Sum = fun(Field) -> lists:sum([maps:get(Field, R) * Scale || {R, _, Scale, _} <- Parts]) end,
    Roll = #{<<"value">> => Sum(<<"value">>), <<"min">> => Sum(<<"min">>), <<"max">> => Sum(<<"max">>)},
    case Parts =/= [] andalso lists:all(fun retinue_poe2_trade_item:sane_number/1, maps:values(Roll)) of
        false -> State;
        true ->
            Id = id(Name),
            Keys = lists:usort(lists:append([K || {_, K, _, _} <- Parts])),
            Next = Inputs#{Name => [{Roll, [Id | Keys]}]},
            Count = lists:max([N || {_, _, _, N} <- Parts]),
            case length(Parts) >= Count andalso maps:is_key(Id, Labels) of
                false -> {Next, Rows, Merged};
                true ->
                    Row = row(Id, Roll, Visibility =:= hidden, Labels),
                    Targets = case Visibility of
                        hidden -> Merged;
                        visible -> lists:foldl(fun(K, Acc) ->
                            Acc#{K => maps:get(K, Acc, []) ++ [Id]}
                        end, Merged, Keys)
                    end,
                    {Next, [Row | Rows], Targets}
            end
    end.

id(Name) -> <<"pseudo.pseudo_", (atom_to_binary(Name))/binary>>.

row(Id, #{<<"value">> := Value} = Roll, Hidden, Labels) ->
    Pattern = case maps:get(Id, Labels) of
        <<"+#", Tail/binary>> when Value < 0 -> <<"#", Tail/binary>>;
        Label -> Label
    end,
    Rendered = binary:replace(Pattern, <<"#">>, retinue_poe2_trade_item:format_number(Value)),
    Text = case {Id, Value} of
        {<<"pseudo.pseudo_number_of_", _/binary>>, 1} ->
            binary:replace(Rendered, <<"Modifiers">>, <<"Modifier">>);
        _ -> Rendered
    end,
    Row = #{<<"id">> => Id, <<"key">> => Id, <<"section">> => <<"pseudo">>,
            <<"text">> => Text, <<"min">> => Value, <<"max">> => Value,
            <<"magnitudes">> => [Roll], <<"supported">> => true, <<"hidden">> => Hidden,
            <<"resolution">> => <<"resolved">>},
    Row#{<<"ranges">> => retinue_poe2_trade_profiles:ranges(Row)}.

%% Count affixes by advanced clipboard block, not by the number of stat lines.
%% Without a complete classification, guessing open slots is misleading.
affixes(#{<<"rarity">> := Rarity, <<"modifiers">> := Rows} = Item, Labels)
  when Rarity =:= <<"Magic">>; Rarity =:= <<"Rare">> ->
    Affixes = [R || #{<<"section">> := S} = R <- Rows,
                    lists:member(S, [<<"explicit">>, <<"desecrated">>, <<"crafted">>, <<"fractured">>])],
    Blocks = [D || #{<<"decorator">> := #{<<"group">> := _, <<"affix">> := A} = D} <- Affixes,
                   A =:= <<"Prefix">> orelse A =:= <<"Suffix">>],
    case Blocks =/= [] andalso length(Blocks) =:= length(Affixes)
         andalso not maps:get(<<"unidentified">>, Item, false) of
        false -> [];
        true ->
            Groups = maps:from_list([{maps:get(<<"group">>, D), maps:get(<<"affix">>, D)} || D <- Blocks]),
            P = length([ok || <<"Prefix">> <- maps:values(Groups)]),
            S = map_size(Groups) - P,
            Crafted = length(lists:usort([maps:get(<<"group">>, D) ||
                #{<<"section">> := Section, <<"decorator">> := D} <- Affixes,
                Section =:= <<"crafted">> orelse lists:member(<<"Crafted">>, maps:get(<<"tags">>, D, []))])),
            Limit = case {Rarity, maps:get(<<"category">>, Item, null)} of
                {<<"Magic">>, _} -> 1;
                {_, <<"jewel", _/binary>>} -> 2;
                {_, <<"map.tablet">>} -> 2;
                _ -> 3
            end,
            PL = Limit + increase(<<"local_maximum_prefixes_allowed_+">>, Rows),
            SL = Limit + increase(<<"local_maximum_suffixes_allowed_+">>, Rows),
            Mutable = not maps:get(<<"corrupted">>, Item, false) andalso
                not lists:any(fun(#{<<"text">> := T}) ->
                    lists:member(T, [<<"Mirrored">>, <<"Unmodifiable">>, <<"Sanctified">>, <<"Twice Corrupted">>])
                end, maps:get(<<"conditions">>, Item, [])),
            Open = case Mutable of
                false -> [];
                true -> [{number_of_empty_prefix_mods, PL - P, PL, false},
                         {number_of_empty_suffix_mods, SL - S, SL, false}] ++
                    [{number_of_empty_affix_mods, PL + SL - P - S, PL + SL, true} || PL > P, SL > S]
            end,
            Counts = [{number_of_affix_mods, P + S, PL + SL, P + S =< PL + SL},
                      {number_of_crafted_mods, Crafted, Crafted, false} | Open],
            [row(id(Name), #{<<"value">> => N, <<"min">> => 1, <<"max">> => max(N, Max)}, Hide, Labels)
             || {Name, N, Max, Hide} <- Counts, N > 0, maps:is_key(id(Name), Labels)]
    end;
affixes(_, _) -> [].

increase(Stat, Rows) ->
    lists:sum([V || #{<<"section">> := <<"implicit">>, <<"internal_ids">> := [Id],
                      <<"min">> := V} <- Rows, Id =:= Stat, is_integer(V), abs(V) =< 6]).
