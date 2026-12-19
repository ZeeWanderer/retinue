-module(retinue_poe2_prices).
-behaviour(gen_server).
-export([start_link/0, submit/4, rates/3, session_rates/4, league_hash/1, estimate/4, rates/4, quotes/0]).
-export([init/1, handle_cast/2, handle_call/3, handle_info/2, code_change/3]).

-define(WEEK, 604800000).

%% One overview covers every currency in a league. Its network wait and
%% negative cache are independent of both trade and equipment prediction.
start_link() -> gen_server:start_link({local, ?MODULE}, ?MODULE, [], []).
submit(From, League, Id, Quote) -> gen_server:cast(?MODULE, {quote, From, League, Id, Quote}).
rates(From, League, Currencies) -> gen_server:cast(?MODULE, {rates, From, League, Currencies}).
session_rates(From, League, Quote, Names) ->
    gen_server:cast(?MODULE, {session_rates, From, League, Quote, Names}).
init([]) -> {ok, undefined}.
code_change(_, _, _) -> {ok, undefined}.
handle_call(_, _, State) -> {reply, {error, unsupported_request}, State}.
handle_cast({quote, From, League, Id, Quote}, State) ->
    respond(From, League, State, fun(Feed, Now) ->
        #{<<"estimate">> => estimate(Feed, Id, Quote, Now)}
    end);
handle_cast({rates, From, League, Currencies}, State) ->
    respond(From, League, State, fun(Feed, Now) ->
        #{<<"rates">> => rates(Feed, League, Currencies, Now)}
    end);
handle_cast({session_rates, From, League, Quote, Names}, State) ->
    Currencies = lists:uniq([Quote | [Id || {_, Id} <- Names]]),
    Project = fun(Feed, Now) ->
        Factors = maps:from_list([{Id, F} || #{<<"currency">> := Id, <<"factor">> := F} <-
            rates(Feed, League, Currencies, Now)]),
        %% A quote denominated in the selected unit needs no exchange rate.
        Units = Factors#{Quote => 1.0},
        #{<<"rates">> => [#{<<"currency">> => Label, <<"factor">> => maps:get(Id, Units)}
                             || {Label, Id} <- Names, is_map_key(Id, Units)]}
    end,
    case Currencies of
        [Quote] ->
            deliver(From, {ok, Project(undefined, 0)}),
            {noreply, State, idle_timeout(State)};
        _ -> respond(From, League, State, Project)
    end;
handle_cast(_, State) -> {noreply, State}.
handle_info(timeout, _) -> {noreply, undefined, hibernate};
handle_info(_, State) -> {noreply, State}.

respond(From, League, State, Project) ->
    Now = erlang:monotonic_time(second),
    {League, _, Feed} = Next = case State of
        {League, Until, _} when Until > Now -> State;
        _ ->
            case overview(League) of
                undefined -> {League, Now + 60, undefined};
                Data -> {League, Now + 300, Data}
            end
    end,
    deliver(From, {ok, Project(Feed, erlang:system_time(millisecond))}),
    {noreply, Next, idle_timeout(Next)}.

idle_timeout(undefined) -> hibernate;
idle_timeout({_, Expiry, _}) -> max(0, Expiry - erlang:monotonic_time(second)) * 1000.

deliver(From, Reply) ->
    case From of
        {local, Pid, RequestId} -> Pid ! {poe2_trade_result, RequestId, Reply};
        _ -> gen_server:reply(From, Reply)
    end.

quotes() -> [<<"exalted">>, <<"chaos">>, <<"annul">>, <<"divine">>].

%% The graph may label a fallback league. Never use that league's economy
%% to reorder another league's sellers.
rates({Times, Prices, Source}, League, [Popular | _] = Currencies, Now)
  when Source =:= undefined; Source =:= null; Source =:= <<>>; Source =:= League ->
    [Base | _] = Quotes = quotes(),
    Bridge = lists:last(Quotes),
    Latest = fun(Id, Q) ->
        try
            Rows = maps:get(Q, maps:get(Id, Prices)),
            {_, Price, _} = lists:last(samples(Id, Q, Rows, Times, Prices, Now)),
            true = Price >= 1.0e-12,
            Price
        catch error:_ -> undefined end
    end,
    BridgePrice = Latest(Bridge, Base),
    Unit = fun
        (Id) when Id =:= Base -> 1;
        (Id) when Id =:= Bridge -> BridgePrice;
        (Id) ->
            case Latest(Id, Base) of
                undefined when is_number(BridgePrice) ->
                    case Latest(Id, Bridge) of
                        undefined -> undefined;
                        P -> P * BridgePrice
                    end;
                Direct -> Direct
            end
    end,
    case Unit(Popular) of
        undefined -> [];
        Denom ->
            [#{<<"currency">> => Id, <<"factor">> => P / Denom}
             || Id <- Currencies, P <- [case Id of Popular -> Denom; _ -> Unit(Id) end],
                is_number(P), P > 0]
    end;
rates(_, _, _, _) -> [].

%% The CDN key uses JavaScript signed XOR and double multiplication, not
%% wrapping integer FNV-1a. The distinction affects even ASCII league names.
league_hash(League) ->
    Utf16 = unicode:characters_to_binary(League, utf8, {utf16, big}),
    Hash = hash(Utf16, 16#811c9dc5),
    binary:encode_hex(<<Hash:32>>, lowercase).

hash(<<>>, H) -> H;
hash(<<U:16, Rest/binary>>, H) ->
    <<Signed:32/signed>> = <<(H bxor U):32>>,
    hash(Rest, trunc(float(Signed) * 16#1000193) band 16#ffffffff).

overview(League) ->
    try
        {ok, 200, _, Body} = retinue_poe2_trade_http:prices(league_hash(League)),
        #{<<"timestamps">> := Times, <<"prices">> := Prices,
          <<"updatedAt">> := Updated} = Data = json:decode(Body),
        true = is_integer(Updated) andalso is_map(Prices) andalso map_size(Prices) =< 8192,
        true = is_list(Times) andalso length(Times) =< 4096,
        {list_to_tuple(Times), Prices, maps:get(<<"sourceLeague">>, Data, undefined)}
    catch _:_ -> undefined end.

estimate({Times, Prices, Source}, Id, Preferred, Now) ->
    try
        Values = maps:get(Id, Prices),
        Series = [{Q, samples(Id, Q, maps:get(Q, Values, []), Times, Prices, Now)}
                  || Q <- quotes(), Q =/= Id],
        Best = lists:foldl(fun({Time, _, Stock}, Acc) ->
            Acc#{Time => max(Stock, maps:get(Time, Acc, 0))}
        end, #{}, lists:append([Rows || {_, Rows} <- Series])),
        Candidates = [{{Last, Q =:= Preferred, Stock}, Q, Points} ||
            {Q, Rows} <- Series,
            Points <- [[{T, P, S} || {T, P, S} <- Rows, S >= 3 orelse S >= maps:get(T, Best)]],
            Points =/= [], {Last, _, Stock} <- [lists:last(Points)]],
        {_, Currency, Points} = lists:max(Candidates),
        {_, Amount, _} = lists:last(Points),
        Base = #{<<"amount">> => Amount, <<"currency">> => Currency,
                 <<"history">> => [P || {_, P, _} <- Points],
                 <<"sample_times">> => [T || {T, _, _} <- Points]},
        case Source of
            L when is_binary(L), byte_size(L) > 0, byte_size(L) =< 128 ->
                Base#{<<"source_league">> => L};
            _ -> Base
        end
    catch _:_ -> null end;
estimate(_, _, _, _) -> null.

samples(Id, Q, Rows, Times, Prices, Now) when is_list(Rows), length(Rows) =< 4096 ->
    Valid = [{T, P, S} || [I, P, S] <- Rows, is_integer(I), I >= 0, I < tuple_size(Times),
             T <- [element(I + 1, Times)], is_integer(T), T >= Now - ?WEEK, T =< Now,
             is_number(P), P > 0, P =< 1.0e12, is_number(S), S > 0,
             plausible(Id, Q, I, P, Prices)],
    lists:ukeysort(1, Valid).

plausible(Id, Q, I, P, Prices) ->
    Parent = case Id of
        <<"transmutation-shard">> -> <<"transmute">>;
        <<"chance-shard">> -> <<"chance">>;
        <<"regal-shard">> -> <<"regal">>;
        <<"artificers-shard">> -> <<"artificers">>;
        _ -> undefined
    end,
    case Parent of
        undefined -> true;
        Q -> P =< 1;
        _ ->
            Full = maps:get(Q, maps:get(Parent, Prices, #{}), []),
            lists:any(fun
                ([Index, Price, Stock]) -> Index =:= I andalso is_number(Price) andalso
                    Price >= P andalso is_number(Stock) andalso Stock > 0;
                (_) -> false
            end, Full)
    end.
