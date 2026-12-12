-module(retinue_poe2_exchange).
-export([catalog/1, item/3, options/1, build/4, result/3]).

catalog(#{<<"result">> := Groups}) ->
    Rows = [{Name, Id} || #{<<"entries">> := Entries} <- Groups,
        #{<<"text">> := Name, <<"id">> := Id} <- Entries,
        is_binary(Name), byte_size(Name) > 0, byte_size(Name) =< 256,
        is_binary(Id), byte_size(Id) =< 128, Id =/= <<"sep">>,
        re:run(Id, <<"^[a-z0-9_-]+$">>) =/= nomatch],
    true = Rows =/= [] andalso length(Rows) =< 8192,
    {ok, maps:groups_from_list(fun({Name, _}) -> Name end,
                               fun({_, Id}) -> Id end, lists:usort(Rows))}.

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
    #{<<"currency">> => Quotes, <<"status">> => [
        #{<<"id">> => <<"online">>, <<"text">> => <<"Online">>},
        #{<<"id">> => <<"any">>, <<"text">> => <<"Any">>}]}.

label(<<"exalted">>) -> <<"Exalted Orb">>;
label(<<"chaos">>) -> <<"Chaos Orb">>;
label(<<"annul">>) -> <<"Orb of Annulment">>;
label(<<"divine">>) -> <<"Divine Orb">>.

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
       #{<<"query">> := #{<<"want">> := [Want], <<"have">> := [Have]}, <<"sort">> := Sort})
  when is_map(Offers), map_size(Offers) =< 1000, is_integer(Total), Total >= 0,
       is_binary(Id), byte_size(Id) > 0, byte_size(Id) =< 2048 ->
    try
        {match, _} = re:run(Id, <<"^[a-zA-Z0-9_-]+$">>),
        [{By, Direction}] = maps:to_list(Sort),
        Rows = [Row || Offer <- maps:values(Offers), Row <- listing(Offer, Want, Have)],
        Sorted = lists:sort(fun(A, B) -> key(A, By) =< key(B, By) end, Rows),
        Ordered = case Direction of <<"asc">> -> Sorted; <<"desc">> -> lists:reverse(Sorted) end,
        Url = <<"https://www.pathofexile.com/trade2/exchange/poe2/",
                (uri_string:quote(League))/binary, "/", Id/binary>>,
        {ok, #{<<"search_id">> => Id, <<"total">> => Total, <<"returned">> => length(Ordered),
               <<"next_offset">> => null, <<"listings">> => Ordered, <<"url">> => Url}, []}
    catch _:_ -> retinue_poe2_trade_query:error(invalid_search_response) end;
result(_, _, _) -> retinue_poe2_trade_query:error(invalid_search_response).

key(#{<<"stock">> := S, <<"id">> := Id}, <<"stock">>) -> {S, Id};
key(#{<<"amount">> := A, <<"lot">> := L, <<"id">> := Id}, _) -> {A / L, Id}.

listing(#{<<"id">> := Id, <<"listing">> := #{<<"account">> := #{<<"name">> := Name} = Account,
          <<"indexed">> := Indexed, <<"offers">> := [#{
            <<"exchange">> := #{<<"currency">> := Have, <<"amount">> := Amount},
            <<"item">> := #{<<"currency">> := Want, <<"amount">> := Lot, <<"stock">> := Stock}} | _]}},
        Want, Have)
  when is_binary(Id), byte_size(Id) =< 256, is_binary(Name), byte_size(Name) =< 256,
       is_binary(Indexed), byte_size(Indexed) =< 64, is_integer(Stock), Stock > 0, Stock =< 4294967295,
       is_number(Amount), Amount > 0, Amount =< 1.0e12, is_number(Lot), Lot >= 1, Lot =< 1.0e12 ->
    [#{<<"id">> => Id, <<"name">> => <<>>, <<"base">> => Want, <<"account">> => Name,
       <<"amount">> => Amount, <<"currency">> => Have, <<"lot">> => Lot, <<"stock">> => Stock,
       <<"online">> => is_map(maps:get(<<"online">>, Account, null)), <<"indexed">> => Indexed,
       <<"indexed_at">> => case retinue_time:parse(Indexed) of
           {ok, Millis} -> Millis div 1000;
           error -> null
       end}];
listing(_, _, _) -> [].
