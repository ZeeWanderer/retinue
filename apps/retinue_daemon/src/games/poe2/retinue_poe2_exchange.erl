-module(retinue_poe2_exchange).
-export([catalog/1, editor/1, currency_ids/2, item/3, options/1, build/4, build_market/3, result/3]).

catalog(#{<<"result">> := Groups}) ->
    Rows = [{Name, Id} || #{<<"entries">> := Entries} <- Groups,
        #{<<"text">> := Name, <<"id">> := Id} <- Entries,
        is_binary(Name), byte_size(Name) > 0, byte_size(Name) =< 256,
        is_binary(Id), byte_size(Id) =< 128, Id =/= <<"sep">>,
        re:run(Id, <<"^[a-z0-9_-]+$">>) =/= nomatch],
    true = Rows =/= [] andalso length(Rows) =< 8192,
    {ok, maps:groups_from_list(fun({Name, _}) -> Name end,
                               fun({_, Id}) -> Id end, lists:usort(Rows))}.

%% Whispers can use a trade code or its display name. Never pick an
%% arbitrary ID when the catalog distinguishes multiple items of one name.
currency_ids(Catalog, Labels) ->
    Ids = maps:from_keys(retinue_poe2_prices:quotes() ++ lists:append(maps:values(Catalog)), true),
    lists:filtermap(fun(Label) ->
        case {maps:is_key(Label, Ids), maps:get(Label, Catalog, [])} of
            {true, _} -> {true, {Label, Label}};
            {false, [Id]} -> {true, {Label, Id}};
            _ -> false
        end
    end, Labels).

editor(Catalog) ->
    Rows = [#{<<"id">> => Id, <<"text">> => case Ids of
                [_] -> Name;
                _ -> <<Name/binary, " (", Id/binary, ")">>
            end} || {Name, Ids} <- lists:sort(maps:to_list(Catalog)), Id <- Ids],
    #{<<"currencies">> => lists:uniq(fun(#{<<"id">> := Id}) -> Id end, Rows),
      <<"search_options">> => #{<<"status">> => statuses()}}.

item(Item, Text, Id) ->
    Count = case re:run(Text, <<"(?m)^Stack Size: ([1-9][0-9]{0,8})/">>, [{capture, [1], binary}]) of
        {match, [N]} -> binary_to_integer(N);
        _ -> 1
    end,
    Stock = #{<<"key">> => <<"stock">>, <<"id">> => <<"stock">>, <<"text">> => <<"Stock">>,
        <<"min">> => Count, <<"section">> => <<"property">>, <<"supported">> => true,
        <<"selected">> => true, <<"ranges">> => #{<<"allmods">> => #{<<"min">> => Count}}},
    Item#{<<"exchange_id">> => Id, <<"stack_size">> => Count,
          <<"auto_search">> => true, <<"base_required">> => true, <<"modifiers">> => [Stock]}.

options(Id) ->
    Quotes = [#{<<"id">> => Q, <<"text">> => label(Q)} || Q <- retinue_poe2_prices:quotes(), Q =/= Id],
    #{<<"currency">> => Quotes, <<"status">> => statuses()}.

statuses() ->
    [
        #{<<"id">> => <<"online">>, <<"text">> => <<"Online">>},
        #{<<"id">> => <<"any">>, <<"text">> => <<"Any">>}].

label(<<"exalted">>) -> <<"Exalted Orb">>;
label(<<"chaos">>) -> <<"Chaos Orb">>;
label(<<"annul">>) -> <<"Orb of Annulment">>;
label(<<"divine">>) -> <<"Divine Orb">>.

build_market(Request, Catalog, Leagues) ->
    try
        #{<<"league">> := League, <<"have">> := Have, <<"want">> := Want} = Request,
        true = lists:any(fun(#{<<"id">> := Id}) -> Id =:= League end, Leagues),
        true = Have =/= [] andalso Want =/= [] andalso length(Have) =< 32 andalso length(Want) =< 32,
        Ids = Have ++ Want,
        true = length(lists:usort(Ids)) =:= length(Ids),
        Known = maps:from_keys(lists:append(maps:values(Catalog)), true),
        true = lists:all(fun(Id) -> maps:is_key(Id, Known) end, Ids),
        Status = option(<<"status">>, Request, #{<<"status">> => statuses()}),
        Query = #{<<"have">> => Have, <<"want">> => Want, <<"status">> => #{<<"option">> => Status}},
        Grouped = case maps:get(<<"collapse">>, Request, false) of
            true -> Query#{<<"collapse">> => true};
            false -> Query
        end,
        Range = maps:get(<<"stock">>, Request, #{}),
        true = maps:keys(Range) -- [<<"min">>, <<"max">>] =:= [],
        true = lists:all(fun(N) -> is_integer(N) andalso N > 0 andalso N =< 1000000000 end, maps:values(Range)),
        true = maps:get(<<"min">>, Range, 1) =< maps:get(<<"max">>, Range, 1000000000),
        Filtered = case map_size(Range) of
            0 -> Grouped;
            _ -> Grouped#{<<"stock">> => Range}
        end,
        {ok, #{<<"engine">> => <<"new">>, <<"query">> => Filtered}}
    catch _:_ -> retinue_poe2_trade_query:error(invalid_search_options) end.

build(Request, #{<<"exchange_id">> := Want}, Leagues, Options) ->
    try
        League = maps:get(<<"league">>, Request),
        true = lists:any(fun(#{<<"id">> := Id}) -> Id =:= League end, Leagues),
        Have = option(<<"currency">>, Request, Options),
        Status = option(<<"status">>, Request, Options),
        Direction = maps:get(<<"sort">>, Request, <<"asc">>),
        true = lists:member(Direction, [<<"asc">>, <<"desc">>]),
        By = case maps:get(<<"sort_by">>, Request, <<"price">>) of
            <<"price">> -> <<"have">>;
            <<"stock">> -> <<"stock">>
        end,
        Stock = case maps:get(<<"filters">>, Request, []) of
            [] -> #{};
            [#{<<"id">> := <<"stock">>} = F] ->
                Range = maps:map(fun(_, N) when is_number(N), N >= 1, N =< 1000000000,
                                              trunc(N) == N -> trunc(N) end,
                                 maps:with([<<"min">>, <<"max">>], F)),
                true = maps:get(<<"min">>, Range, 1) =< maps:get(<<"max">>, Range, 1000000000),
                Range
        end,
        {ok, #{<<"engine">> => <<"new">>, <<"sort">> => #{By => Direction},
               <<"query">> => #{<<"have">> => [Have], <<"want">> => [Want],
                                <<"status">> => #{<<"option">> => Status}, <<"stock">> => Stock}}}
    catch _:_ -> retinue_poe2_trade_query:error(invalid_search_options) end.

option(Key, Request, Options) ->
    Id = maps:get(Key, Request),
    true = lists:any(fun(#{<<"id">> := Value}) -> Id =:= Value end, maps:get(Key, Options)),
    Id.

%% The exchange returns complete offers in an object, not ordered ids requiring /fetch.
result(#{<<"result">> := Offers, <<"id">> := Id, <<"total">> := Total}, League,
       #{<<"query">> := #{<<"want">> := Want, <<"have">> := Have}} = Request)
  when is_map(Offers), map_size(Offers) =< 1000, is_integer(Total), Total >= 0,
       is_binary(Id), byte_size(Id) > 0, byte_size(Id) =< 2048 ->
    try
        {match, _} = re:run(Id, <<"^[a-zA-Z0-9_-]+$">>),
        Wants = maps:from_keys(Want, true),
        Haves = maps:from_keys(Have, true),
        {_, Rows} = lists:foldl(fun(Offer, {N, Acc}) ->
            More = listings(Offer, Wants, Haves),
            Count = N + length(More),
            true = Count =< 2048,
            {Count, More ++ Acc}
        end, {0, []}, maps:values(Offers)),
        Ordered = order(Rows, maps:get(<<"sort">>, Request, undefined)),
        Url = <<"https://www.pathofexile.com/trade2/exchange/poe2/",
                (uri_string:quote(League))/binary, "/", Id/binary>>,
        {ok, #{<<"search_id">> => Id, <<"total">> => Total, <<"returned">> => length(Ordered),
               <<"next_offset">> => null, <<"listings">> => Ordered, <<"url">> => Url}, []}
    catch _:_ -> retinue_poe2_trade_query:error(invalid_search_response) end;
result(_, _, _) -> retinue_poe2_trade_query:error(invalid_search_response).

%% Market returns all pairs for a seller together. A single price ordering
%% only has meaning for the one-pair queries issued by Evaluate.
order(Rows, undefined) ->
    lists:sort(fun(A, B) ->
        {maps:get(<<"account">>, A), maps:get(<<"id">>, A)} =<
        {maps:get(<<"account">>, B), maps:get(<<"id">>, B)}
    end, Rows);
order(Rows, Sort) ->
    [{By, Direction}] = maps:to_list(Sort),
    Sorted = lists:sort(fun(A, B) -> key(A, By) =< key(B, By) end, Rows),
    case Direction of <<"asc">> -> Sorted; <<"desc">> -> lists:reverse(Sorted) end.

key(#{<<"stock">> := S, <<"id">> := Id}, <<"stock">>) -> {S, Id};
key(#{<<"amount">> := A, <<"lot">> := L, <<"id">> := Id}, _) -> {A / L, Id}.

listings(#{<<"id">> := Id, <<"listing">> := #{<<"account">> := #{<<"name">> := Name} = Account,
           <<"indexed">> := Indexed, <<"offers">> := Offers}}, Wants, Haves)
  when is_binary(Id), byte_size(Id) =< 256, is_binary(Name), byte_size(Name) =< 256,
       is_binary(Indexed), byte_size(Indexed) =< 64, is_list(Offers) ->
    true = length(Offers) =< 1024,
    Time = case retinue_time:parse(Indexed) of
        {ok, Millis} -> Millis div 1000;
        error -> null
    end,
    Seller = #{<<"id">> => Id, <<"name">> => <<>>, <<"account">> => Name,
               <<"online">> => is_map(maps:get(<<"online">>, Account, null)),
               <<"indexed">> => Indexed, <<"indexed_at">> => Time},
    [Seller#{<<"base">> => Want, <<"amount">> => Amount, <<"currency">> => Have,
             <<"lot">> => Lot, <<"stock">> => Stock}
        || #{<<"exchange">> := #{<<"currency">> := Have, <<"amount">> := Amount},
             <<"item">> := #{<<"currency">> := Want, <<"amount">> := Lot, <<"stock">> := Stock}} <- Offers,
           is_map_key(Want, Wants), is_map_key(Have, Haves),
           is_integer(Stock), Stock > 0, Stock =< 4294967295, is_number(Amount), Amount > 0,
           Amount =< 1.0e12, is_number(Lot), Lot >= 1, Lot =< 1.0e12];
listings(_, _, _) -> [].
