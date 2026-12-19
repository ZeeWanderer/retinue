-module(retinue_poe2_market_share).
-export([prepare/1, convert/5]).

-define(LIMIT, 262144).
-define(PREFIX, "exile-market:1:").

%% A share is a complete favorite tree, not a trade URL or a result ID.
prepare(Request) ->
    try
        {Direction, Entries} = case maps:with([<<"code">>, <<"entries">>], Request) of
            #{<<"code">> := Code} = P when map_size(P) =:= 1 -> {import, decode(Code)};
            #{<<"entries">> := Rows} = P when map_size(P) =:= 1 -> {export, Rows};
            _ -> throw(invalid_market_share)
        end,
        {ok, Direction, validate(Entries), Entries}
    catch
        throw:Reason -> retinue_poe2_trade_query:error(Reason);
        error:_ -> retinue_poe2_trade_query:error(invalid_market_share)
    end.

decode(<<?PREFIX, Token/binary>> = Code) when byte_size(Code) =< ?LIMIT ->
    Data = base64:decode(Token),
    check(base64:encode(Data) =:= Token, invalid_market_share),
    Root = retinue_poe2_trade_link:unpack(Data, ?LIMIT, 144),
    only(Root, [<<"game">>, <<"type">>, <<"kind">>, <<"entry">>]),
    check(maps:get(<<"game">>, Root) =:= <<"poe2">>, wrong_game),
    Kind = case maps:get(<<"kind">>, Root) of
        <<"search">> -> market;
        <<"exchange">> -> exchange
    end,
    Entry = maps:get(<<"entry">>, Root),
    case maps:get(<<"type">>, Root) of
        <<"favorite">> -> [favorite(Kind, Entry)];
        <<"folder">> ->
            {_, Reversed} = flatten(Kind, Entry, #{}, 1, {0, []}),
            lists:reverse(Reversed)
    end;
decode(Code) when byte_size(Code) > ?LIMIT -> throw(market_share_too_large);
decode(<<"exile-market:", _/binary>>) -> throw(unsupported_market_share_version);
decode(_) -> throw(expected_market_share_code).

flatten(Kind, Folder, Parent, Depth, {Index, Acc}) ->
    check(Depth =< 64, folder_tree_too_deep),
    only(Folder, [<<"name">>, <<"color">>, <<"favorites">>, <<"children">>]),
    #{<<"favorites">> := Favorites, <<"children">> := Children} = Folder,
    check(Index + 1 + length(Favorites) + length(Children) =< 256, market_share_too_large),
    Row = maps:merge(Parent, maps:with([<<"name">>, <<"color">>], Folder)),
    Ref = #{<<"parent">> => Index},
    Rows = [maps:merge(Ref, favorite(Kind, F)) || F <- Favorites],
    lists:foldl(fun(Child, State) -> flatten(Kind, Child, Ref, Depth + 1, State) end,
        {Index + 1 + length(Rows), lists:reverse(Rows, [Row | Acc])}, Children).

favorite(Kind, #{<<"request">> := Request} = Entry) ->
    only(Entry, [<<"name">>, <<"color">>, <<"request">>]),
    Query = maps:get(<<"query">>, Request),
    Draft = case Kind of
        market ->
            only(Request, [<<"query">>, <<"sort">>]),
            retinue_poe2_trade_link:criteria(market, maps:merge(#{<<"stats">> => []}, Query));
        exchange ->
            only(Request, [<<"engine">>, <<"query">>, <<"sort">>]),
            <<"new">> = maps:get(<<"engine">>, Request),
            retinue_poe2_trade_link:criteria(exchange, Query)
    end,
    Sort = case maps:to_list(maps:get(<<"sort">>, Request, #{})) of
        [] -> #{};
        [{By, Direction}] -> #{<<"sort_by">> => By, <<"sort">> => Direction};
        _ -> throw(unsupported_sort)
    end,
    Meta = maps:merge(maps:with([<<"name">>, <<"color">>], Entry), Sort),
    Meta#{atom_to_binary(Kind) => Draft}.

%% The wire format uses preorder parent indexes. A reference must point to a
%% preceding folder, never a local library ID or a second root.
validate([_|_] = Rows) when length(Rows) =< 256 ->
    {Kinds, Folders} = lists:foldl(fun({I, Row}, {Kinds, Depths}) ->
        #{<<"name">> := Name} = Row,
        check(is_binary(Name) andalso byte_size(Name) > 0 andalso byte_size(Name) =< 256,
              invalid_favorite_name),
        check(valid_color(maps:get(<<"color">>, Row, undefined)), invalid_favorite_color),
        Depth = case {I, maps:find(<<"parent">>, Row)} of
            {0, error} -> 1;
            {_, {ok, P}} -> maps:get(P, Depths) + 1
        end,
        case maps:keys(maps:with([<<"market">>, <<"exchange">>], Row)) of
            [] ->
                check(Depth =< 64, folder_tree_too_deep),
                check(not maps:is_key(<<"sort">>, Row) andalso not maps:is_key(<<"sort_by">>, Row),
                      unsupported_sort),
                {Kinds, Depths#{I => Depth}};
            [Kind] ->
                validate_sort(Kind, Row),
                {Kinds#{Kind => true}, Depths}
        end
    end, {#{}, #{}}, lists:enumerate(0, Rows)),
    check(map_size(Folders) =< 128 andalso length(Rows) - map_size(Folders) =< 128, market_share_too_large),
    case maps:keys(Kinds) of
        [] -> market;
        [<<"market">>] -> market;
        [<<"exchange">>] -> exchange;
        _ -> throw(cannot_mix_search_and_exchange)
    end;
validate(_) -> throw(invalid_market_share).

valid_color(undefined) -> true;
valid_color(Color) ->
    lists:member(Color, [<<"bright-red">>, <<"hot-pink">>, <<"vivid-purple">>, <<"lavender">>,
        <<"forest-green">>, <<"bright-green">>, <<"mint-green">>, <<"pale-green">>,
        <<"cyan">>, <<"royal-blue">>, <<"primary-blue">>, <<"sky-blue">>,
        <<"lemon-yellow">>, <<"deep-orange">>, <<"lime-yellow">>, <<"peach">>]).

validate_sort(Kind, Row) ->
    Fields = case Kind of
        <<"exchange">> -> [<<"price">>, <<"stock">>];
        <<"market">> -> [<<"price">>, <<"ilvl">>, <<"quality">>, <<"indexed">>, <<"lvl">>,
                         <<"gem_level">>, <<"gem_sockets">>, <<"dps">>]
    end,
    check(lists:member(maps:get(<<"sort_by">>, Row, <<"price">>), Fields) andalso
          lists:member(maps:get(<<"sort">>, Row, <<"asc">>), [<<"asc">>, <<"desc">>]), unsupported_sort).

convert(Direction, Kind, Rows, Build, Editor) ->
    try
        Ready = [to_site(Row, Kind, Build) || Row <- Rows],
        case Direction of
            import -> {ok, #{<<"entries">> => Rows, <<"catalog">> => Editor()}};
            export -> encode(Kind, Ready)
        end
    catch
        throw:{error, _} = Error -> Error;
        throw:Reason -> retinue_poe2_trade_query:error(Reason);
        error:_ -> retinue_poe2_trade_query:error(invalid_market_share)
    end.

to_site(Row, Kind, Build) ->
    Key = atom_to_binary(Kind),
    case maps:take(Key, Row) of
        error -> Row;
        {Draft, Meta} ->
            case Build(Draft) of
                {ok, Request} ->
                    By = maps:get(<<"sort_by">>, Row, <<"price">>),
                    Sort = maps:get(<<"sort">>, Row, <<"asc">>),
                    Full = Request#{<<"sort">> => #{By => Sort}},
                    (maps:without([<<"sort">>, <<"sort_by">>], Meta))#{<<"request">> => Full};
                Error -> throw(Error)
            end
    end.

encode(Kind, [Root|Rest]) ->
    Tab = case Kind of market -> <<"search">>; exchange -> <<"exchange">> end,
    {Type, Entry} = case maps:is_key(<<"request">>, Root) of
        true -> {<<"favorite">>, Root};
        false ->
            Children = maps:groups_from_list(fun({_, R}) -> maps:get(<<"parent">>, R) end,
                                             lists:enumerate(1, Rest)),
            {<<"folder">>, folder(0, Root, Children)}
    end,
    Bytes = json:encode(#{game => <<"poe2">>, kind => Tab, type => Type, entry => Entry}),
    check(iolist_size(Bytes) =< ?LIMIT, market_share_too_large),
    Code = <<?PREFIX, (base64:encode(zlib:gzip(Bytes)))/binary>>,
    check(byte_size(Code) =< ?LIMIT, market_share_too_large),
    {ok, #{<<"code">> => Code}}.

folder(Index, Row, Children) ->
    {Favorites, Folders} = lists:partition(fun({_, R}) -> maps:is_key(<<"request">>, R) end,
                                           maps:get(Index, Children, [])),
    (maps:remove(<<"parent">>, Row))#{
        <<"favorites">> => [maps:remove(<<"parent">>, F) || {_, F} <- Favorites],
        <<"children">> => [folder(I, F, Children) || {I, F} <- Folders]}.

only(Map, Keys) -> check(maps:keys(Map) -- Keys =:= [], unsupported_market_share_field).
check(true, _) -> ok;
check(false, Reason) -> throw(Reason).
