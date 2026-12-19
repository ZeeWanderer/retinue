-module(retinue_poe2_trade_link).
-export([decode/1, encode/3, unpack/3, criteria/2]).

-define(MAX_URL, 16384).
-define(MAX_QUERY, 65536).

%% A URL carries only the inner query. Never request the URL or adopt its league.
decode(Url) when is_binary(Url), byte_size(Url) =< ?MAX_URL ->
    try
        {Kind, Token} = token(Url),
        check(byte_size(Token) >= 24, result_id_is_not_a_trade_query),
        check(re:run(Token, <<"^[A-Za-z0-9_-]+$">>, [{capture, none}]) =:= match, invalid_trade_link),
        Data = base64:decode(Token, #{mode => urlsafe, padding => false}),
        Query = unpack(Data, ?MAX_QUERY, 16),
        {ok, Kind, criteria(Kind, Query)}
    catch
        throw:Reason -> retinue_poe2_trade_query:error(Reason);
        error:_ -> retinue_poe2_trade_query:error(invalid_trade_link)
    end;
decode(_) -> retinue_poe2_trade_query:error(trade_link_too_long).

encode(Kind, League, #{<<"query">> := Query}) ->
    Path = case Kind of market -> <<"search">>; exchange -> <<"exchange">> end,
    Token = base64:encode(zlib:gzip(json:encode(Query)), #{mode => urlsafe, padding => false}),
    Url = <<"https://pathofexile2.com/trade/", Path/binary, "/poe2/",
            (uri_string:quote(League))/binary, "/", Token/binary>>,
    case byte_size(Url) =< ?MAX_URL of
        true -> {ok, #{<<"url">> => Url}};
        false -> retinue_poe2_trade_query:error(trade_link_too_long)
    end.

token(Url) ->
    #{scheme := <<"https">>, host := Host, path := Path} = Parts = uri_string:parse(Url),
    check(map_size(Parts) =:= 3, invalid_trade_link),
    Segments = binary:split(Path, <<"/">>, [global]),
    Tail = case {Host, Segments} of
        {H, [<<>>, <<"trade">> | Rest]} when H =:= <<"pathofexile2.com">>; H =:= <<"www.pathofexile2.com">> -> Rest;
        {H, [<<>>, Locale, <<"trade">> | Rest]} when H =:= <<"pathofexile2.com">>; H =:= <<"www.pathofexile2.com">> ->
            check(re:run(Locale, <<"^[a-z]{2}(-[A-Za-z]{2})?$">>, [{capture, none}]) =:= match, invalid_trade_link),
            Rest;
        {H, [<<>>, <<"trade2">> | Rest]} when H =:= <<"www.pathofexile.com">>; H =:= <<"pathofexile.com">> -> Rest;
        _ -> throw(expected_poe2_trade_link)
    end,
    case Tail of
        [<<"search">>, <<"poe2">>, League, Id] when League =/= <<>> -> {market, Id};
        [<<"exchange">>, <<"poe2">>, League, Id] when League =/= <<>> -> {exchange, Id};
        _ -> throw(expected_poe2_trade_link)
    end.

unpack(Data, Limit, Depth) ->
    Z = zlib:open(),
    try
        ok = zlib:inflateInit(Z, 31, error),
        Bytes = inflate(Z, Data, Limit, []),
        ok = zlib:inflateEnd(Z),
        json_query(Bytes, Depth)
    after zlib:close(Z) end.

inflate(Z, Data, Left, Acc) ->
    {State, Chunk} = zlib:safeInflate(Z, Data),
    Remaining = Left - iolist_size(Chunk),
    check(Remaining >= 0, trade_query_too_large),
    case State of
        continue -> inflate(Z, [], Remaining, [Chunk | Acc]);
        finished -> iolist_to_binary(lists:reverse([Chunk | Acc]))
    end.

%% Bound nesting while parsing and reject ambiguous duplicate keys rather than
%% letting a decoder decide which filter wins.
json_query(Bytes, Limit) ->
    Start = fun({Depth, _}, Init) ->
        check(Depth < Limit, trade_query_too_deep),
        {Depth + 1, Init}
    end,
    Decoders = #{
        object_start => fun(Acc) -> Start(Acc, #{}) end,
        object_push => fun(Key, Value, {Depth, Map}) ->
            check(not maps:is_key(Key, Map), duplicate_query_key),
            {Depth, Map#{Key => Value}}
        end,
        object_finish => fun({_, Map}, Acc) -> {Map, Acc} end,
        array_start => fun(Acc) -> Start(Acc, []) end,
        array_push => fun(Value, {Depth, List}) -> {Depth, [Value | List]} end,
        array_finish => fun({_, List}, Acc) -> {lists:reverse(List), Acc} end,
        integer => fun(B) when byte_size(B) =< 18 -> binary_to_integer(B) end
    },
    {Query, _, <<>>} = json:decode(Bytes, {0, undefined}, Decoders),
    Query.

criteria(exchange, #{<<"have">> := Have, <<"want">> := Want, <<"status">> := Status} = Q) ->
    only(Q, [<<"status">>, <<"have">>, <<"want">>, <<"collapse">>, <<"stock">>]),
    #{<<"have">> => Have, <<"want">> => Want, <<"status">> => option(Status),
      <<"stock">> => bounds(maps:get(<<"stock">>, Q, #{})),
      <<"collapse">> => maps:get(<<"collapse">>, Q, false)};
criteria(market, #{<<"status">> := Status, <<"stats">> := Stats} = Q) when is_list(Stats) ->
    only(Q, [<<"status">>, <<"stats">>, <<"filters">>, <<"type">>, <<"name">>]),
    Base = maps:get(<<"type">>, Q, undefined),
    check(is_binary(Base) andalso byte_size(Base) > 0, trade_link_needs_item_base),
    Sections = maps:get(<<"filters">>, Q, #{}),
    only(Sections, [<<"trade_filters">>, <<"type_filters">>, <<"misc_filters">>]),
    Types = section(Sections, <<"type_filters">>, [<<"rarity">>]),
    Misc = section(Sections, <<"misc_filters">>, [<<"ilvl">>]),
    Trade = section(Sections, <<"trade_filters">>, [<<"price">>, <<"indexed">>, <<"collapse">>]),
    Price = maps:get(<<"price">>, Trade, #{}),
    only(Price, [<<"option">>, <<"min">>, <<"max">>]),
    Grouped = case optional(Trade, <<"collapse">>) of
        <<"true">> -> true;
        <<"false">> -> false;
        null -> false;
        _ -> throw(unsupported_trade_filter)
    end,
    {Item, Rarity} = case {maps:find(<<"name">>, Q), optional(Types, <<"rarity">>)} of
        {error, R} -> {#{<<"base">> => Base}, R};
        {{ok, Name}, R} when is_binary(Name), (R =:= null orelse R =:= <<"unique">>) ->
            {#{<<"base">> => Base, <<"name">> => Name}, null};
        _ -> throw(unsupported_trade_filter)
    end,
    check(length(Stats) =< 32, invalid_filters),
    Groups = [group(G) || G <- Stats, not empty_group(G)],
    Level = bounds(maps:get(<<"ilvl">>, Misc, #{})),
    Fields = #{<<"item">> => Item, <<"rarity">> => Rarity, <<"groups">> => Groups,
        <<"status">> => option(Status), <<"ungrouped">> => not Grouped,
        <<"currency">> => maps:get(<<"option">>, Price, null), <<"indexed">> => optional(Trade, <<"indexed">>),
        <<"min_price">> => maps:get(<<"min">>, Price, null), <<"max_price">> => maps:get(<<"max">>, Price, null),
        <<"item_level">> => case map_size(Level) of 0 -> null; _ -> Level end},
    maps:filter(fun(_, V) -> V =/= null end, Fields);
criteria(_, _) -> throw(invalid_trade_query).

section(Sections, Name, Fields) ->
    Section = maps:get(Name, Sections, #{}),
    only(Section, [<<"filters">>, <<"disabled">>]),
    check(maps:get(<<"disabled">>, Section, false) =:= false, unsupported_disabled_section),
    Filters = maps:get(<<"filters">>, Section, #{}),
    only(Filters, Fields),
    Filters.

empty_group(#{<<"type">> := <<"and">>, <<"filters">> := []} = Group) ->
    only(Group, [<<"type">>, <<"filters">>, <<"disabled">>]),
    true;
empty_group(_) -> false.

group(#{<<"type">> := Mode, <<"filters">> := Filters} = G) when is_list(Filters) ->
    only(G, [<<"type">>, <<"filters">>, <<"disabled">>, <<"value">>]),
    check(length(Filters) =< 32, invalid_filters),
    check(maps:get(<<"disabled">>, G, false) =:= false, unsupported_disabled_group),
    Range = bounds(maps:get(<<"value">>, G, #{})),
    Range#{<<"mode">> => Mode, <<"filters">> => [stat(F) || F <- Filters]}.

stat(#{<<"id">> := Id} = F) ->
    only(F, [<<"id">>, <<"disabled">>, <<"value">>]),
    Row = case maps:get(<<"value">>, F, #{}) of
        #{<<"option">> := N} = V when is_integer(N), map_size(V) =:= 1 ->
            #{<<"option">> => <<"n:", (integer_to_binary(N))/binary>>};
        #{<<"option">> := S} = V when is_binary(S), map_size(V) =:= 1 ->
            #{<<"option">> => <<"s:", S/binary>>};
        Value -> bounds(Value)
    end,
    Row#{<<"id">> => Id, <<"disabled">> => maps:get(<<"disabled">>, F, false)}.

bounds(Value) ->
    only(Value, [<<"min">>, <<"max">>]),
    maps:filter(fun(_, V) -> V =/= null end, Value).

optional(Map, Key) ->
    case maps:find(Key, Map) of
        {ok, Value} -> option(Value);
        error -> null
    end.

option(#{<<"option">> := Id} = Value) when is_binary(Id), map_size(Value) =:= 1 -> Id;
option(_) -> throw(unsupported_trade_option).

only(Map, Allowed) -> check(maps:keys(Map) -- Allowed =:= [], unsupported_trade_filter).

check(true, _) -> ok;
check(false, Reason) -> throw(Reason).
