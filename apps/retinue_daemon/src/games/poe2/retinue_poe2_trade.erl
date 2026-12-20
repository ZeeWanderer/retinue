-module(retinue_poe2_trade).
-behaviour(gen_server).
-export([start_link/0, start_link/1, request/1, request/2, submit/3, clock/0]).
-export([init/1, handle_call/3, handle_cast/2, handle_info/2, terminate/2, code_change/3]).

start_link() -> start_link(#{}).
start_link(Options) ->
    case maps:get(name, Options, ?MODULE) of
        undefined -> gen_server:start_link(?MODULE, Options, []);
        Name -> gen_server:start_link({local, Name}, ?MODULE, Options, [])
    end.
request(Request) -> request(?MODULE, Request).
request(Server, Request) -> gen_server:call(Server, {request, Request}, 45000).
submit(Recipient, Id, Request) -> gen_server:cast(?MODULE, {request, Recipient, Id, Request}).

init(Options) ->
    process_flag(trap_exit, true),
    {ok, #{http => maps:get(http, Options, fun retinue_poe2_trade_http:request/4),
           enrich => maps:get(enrich, Options, fun retinue_poe2_catalog:enrich/1),
           enrich_cached => maps:get(enrich_cached, Options,
               maps:get(enrich, Options, fun retinue_poe2_catalog:enrich_cached/1)),
           clock => maps:get(clock, Options, fun ?MODULE:clock/0),
           cache => #{}, limits => #{}, results => #{}, recent_details => [], active => undefined}}.

handle_call({request, Request0}, From, State) ->
    case validate(Request0) of
        {error, _} = Error -> {reply, Error, State};
        {ok, Request} -> start_request(Request, From, State)
    end;
handle_call(_, _, State) -> {reply, retinue_poe2_trade_query:error(unsupported_request), State}.

%% A comparison uses an existing item search. It never waits for, or takes
%% a slot from, an in-flight trade fetch.
start_request(#{<<"op">> := <<"trade_rates">>, <<"search_id">> := Id,
                <<"currencies">> := Currencies}, From, State) ->
    case search_entry(Id, State) of
        {{League, _}, #{ids := [_|_]}} ->
            retinue_poe2_prices:rates(From, League, Currencies),
            {noreply, State};
        _ -> {reply, retinue_poe2_trade_query:error(search_expired), State}
    end;
start_request(#{<<"op">> := <<"trade_restore">>} = Request, _, State) ->
    {Reply, _} = execute(Request, State),
    {reply, with_budget(Reply, State), State};
start_request(Request, From, State = #{active := undefined}) ->
    Active = #{request => Request, waiters => [From],
               deadline => erlang:monotonic_time(millisecond) + 42000},
    advance(fun() -> execute(Request, State) end, Active, State);
start_request(Request, From, State = #{active := #{request := Request, waiters := Waiters} = Active})
  when length(Waiters) < 16 ->
    {noreply, State#{active => Active#{waiters => [From | Waiters]}}};
start_request(_, _, State) ->
    {reply, with_budget(retinue_poe2_trade_query:error(trade_busy, 1), State), State}.

handle_cast({request, Recipient, Id, Request0}, State) ->
    From = {local, Recipient, Id},
    case validate(Request0) of
        {error, _} = Error -> reply(From, Error), {noreply, State};
        {ok, Request} ->
            case start_request(Request, From, State) of
                {reply, Reply, Next} -> reply(From, Reply), {noreply, Next};
                Pending -> Pending
            end
    end;
handle_cast(_, State) -> {noreply, State}.
handle_info({trade_io, Pid, Result}, State = #{active := #{pid := Pid, resume := Resume} = Active}) ->
    retire(Active),
    Pending = maps:without([pid, timer, ref, resume], Active),
    advance(fun() -> Resume(Result) end, Pending, State#{active => undefined});
%% A worker already running across a hot upgrade can still return the old envelope.
handle_info({trade_done, Pid, Reply, Next}, State = #{active := #{pid := Pid} = Active})
  when not is_map_key(resume, Active) ->
    retire(Active),
    complete(Reply, Next, Active);
handle_info({trade_timeout, Pid}, State = #{active := #{pid := Pid} = Active}) ->
    exit(Pid, kill),
    retire(Active),
    failed(upstream_timeout, Active, State);
handle_info({'DOWN', Ref, process, _, _}, State = #{active := #{ref := Ref} = Active}) ->
    retire(Active),
    failed(upstream_unavailable, Active, State);
handle_info(_, State) -> {noreply, State}.

%% Only Work crosses a process boundary. Resume and the decoded cache stay on
%% the owner heap, where cache-only requests remain available during I/O.
advance(Step, Active, State) ->
    try Step() of
        {await, Work, Resume, Limits} ->
            Remaining = maps:get(deadline, Active) - erlang:monotonic_time(millisecond),
            case Remaining > 0 of
                false -> failed(upstream_timeout, Active, State);
                true ->
                    Parent = self(),
                    {Pid, Ref} = spawn_opt(fun() ->
                        Parent ! {trade_io, self(), Work()}
                    end, [link, monitor]),
                    Timer = erlang:send_after(Remaining, self(), {trade_timeout, Pid}),
                    Running = Active#{pid => Pid, ref => Ref, timer => Timer, resume => Resume},
                    {noreply, State#{active => Running, limits => Limits}}
            end;
        {Reply, Next} -> complete(Reply, Next, Active)
    catch
        Class:_:Stack ->
            Frames = [{M, F, case A of N when is_integer(N) -> N; Args -> length(Args) end}
                      || {M,F,A,_} <- Stack],
            logger:error("Trade request failed (~p): ~p", [Class, Frames]),
            failed(upstream_unavailable, Active, State)
    end.

then({await, Work, Resume, Limits}, Continue) ->
    {await, Work, fun(Result) -> then(Resume(Result), Continue) end, Limits};
then(Result, Continue) -> Continue(Result).

complete(Reply, Next, Active) ->
    finish(with_budget(Reply, Next), Active),
    Cache = case maps:get(discard_stats, Active, false) of
        true -> maps:without([stats, items], maps:get(cache, Next));
        false -> maps:get(cache, Next)
    end,
    Results = case maps:get(discard_results, Active, false) of
        true -> #{};
        false -> maps:get(results, Next)
    end,
    Recent = case maps:get(discard_results, Active, false) of
        true -> [];
        false -> maps:get(recent_details, Next, [])
    end,
    {noreply, Next#{cache => Cache, recent_details => Recent, results => Results, active => undefined}}.

failed(Reason, Active, State) ->
    Limits = maps:get(limits, State),
    Next = State#{active => undefined, limits => Limits#{global => now(State) + 60}},
    finish(with_budget(retinue_poe2_trade_query:error(Reason, 60), Next), Active),
    {noreply, Next}.

with_budget({Status, Data}, State) when is_map(Data) ->
    {Status, Data#{<<"rate_budget">> => retinue_poe2_trade_http:budget(
        maps:get(limits, State), now(State))}};
with_budget(Reply, _) -> Reply.

retire(#{ref := Ref, timer := Timer}) ->
    erlang:cancel_timer(Timer),
    erlang:demonitor(Ref, [flush]).

finish(Reply, #{waiters := Waiters}) ->
    lists:foreach(fun(From) -> reply(From, Reply) end, Waiters).

reply(From, {overview, League, Id, Quote}) -> retinue_poe2_prices:submit(From, League, Id, Quote);
reply(From, {session_rates, League, Quote, Names}) ->
    retinue_poe2_prices:session_rates(From, League, Quote, Names);
reply(From, {predict, League, Item}) -> retinue_poe2_prediction:submit(From, League, Item);
reply({local, Recipient, Id}, Reply) -> Recipient ! {poe2_trade_result, Id, Reply};
reply(From, Reply) -> gen_server:reply(From, Reply).

terminate(_, #{active := #{pid := Pid}}) -> exit(Pid, shutdown), ok;
terminate(_, _) -> ok.
code_change(_, State0, _) ->
    Active = case maps:get(active, State0) of
        undefined -> undefined;
        Worker -> Worker#{discard_stats => true, discard_results => true}
    end,
    State = State0#{cache => maps:without([stats, items], maps:get(cache, State0)),
                    results => #{}, recent_details => [], active => Active},
    case erlang:fun_info(maps:get(clock, State), module) of
        {module, ?MODULE} -> {ok, State#{clock => fun ?MODULE:clock/0}};
        _ -> {ok, State}
    end.

clock() -> erlang:system_time(second).

validate(#{<<"op">> := <<"trade_leagues">>}) -> {ok, #{<<"op">> => <<"trade_leagues">>}};
validate(#{<<"op">> := <<"market_share">>} = Request) ->
    {ok, maps:with([<<"op">>, <<"entries">>, <<"code">>], Request)};
validate(#{<<"op">> := <<"market_link">>} = Request) ->
    case maps:with([<<"url">>, <<"market">>, <<"exchange">>], Request) of
        Payload when map_size(Payload) =:= 1 -> {ok, Payload#{<<"op">> => <<"market_link">>}};
        _ -> retinue_poe2_trade_query:error(invalid_trade_link)
    end;
validate(#{<<"op">> := <<"exchange_catalog">>}) -> {ok, #{<<"op">> => <<"exchange_catalog">>}};
validate(#{<<"op">> := <<"exchange_search">>, <<"have">> := [_|_] = Have,
           <<"want">> := [_|_] = Want} = Request) when length(Have) =< 32, length(Want) =< 32 ->
    {ok, maps:with([<<"op">>, <<"have">>, <<"want">>, <<"league">>, <<"status">>,
                    <<"collapse">>, <<"stock">>, <<"refresh">>], Request)};
validate(#{<<"op">> := <<"market_catalog">>} = Request) ->
    {ok, maps:with([<<"op">>, <<"include_stats">>], Request)};
validate(#{<<"op">> := <<"market_search">>, <<"item">> := #{<<"base">> := Base}} = Request)
  when is_binary(Base), byte_size(Base) > 0, byte_size(Base) =< 256 ->
    {ok, maps:with([<<"op">>, <<"item">>, <<"league">>, <<"status">>, <<"currency">>,
                    <<"min_price">>, <<"max_price">>, <<"ungrouped">>, <<"indexed">>, <<"sort">>, <<"sort_by">>, <<"refresh">>,
                    <<"groups">>, <<"rarity">>, <<"item_level">>], Request)};
validate(#{<<"op">> := <<"trade_rates">>, <<"league">> := League,
           <<"currencies">> := [Quote | Labels] = Currencies} = Request)
  when not is_map_key(<<"search_id">>, Request), is_binary(League),
       byte_size(League) > 0, byte_size(League) =< 256, length(Labels) =< 127 ->
    case lists:member(Quote, retinue_poe2_prices:quotes()) andalso valid_currencies(Currencies) of
        true -> {ok, maps:with([<<"op">>, <<"league">>, <<"currencies">>], Request)};
        false -> retinue_poe2_trade_query:error(invalid_trade_request)
    end;
validate(#{<<"op">> := <<"trade_rates">>, <<"search_id">> := Id,
           <<"currencies">> := Currencies} = Request)
  when not is_map_key(<<"league">>, Request), is_binary(Id), byte_size(Id) > 0, byte_size(Id) =< 1024,
       length(Currencies) >= 2, length(Currencies) =< 128 ->
    case valid_currencies(Currencies) of
        true -> {ok, maps:with([<<"op">>, <<"search_id">>, <<"currencies">>], Request)};
        false -> retinue_poe2_trade_query:error(invalid_trade_request)
    end;
validate(#{<<"op">> := <<"trade_fetch">>, <<"search_id">> := Id, <<"offset">> := Offset} = Request)
  when is_binary(Id), byte_size(Id) > 0, byte_size(Id) =< 1024,
       is_integer(Offset), Offset >= 0, Offset < 10000, Offset rem 10 =:= 0 ->
    {ok, maps:with([<<"op">>, <<"search_id">>, <<"offset">>], Request)};
validate(#{<<"op">> := <<"trade_item">>, <<"recipes">> := Recipes} = Request) ->
    case retinue_poe2_trade_profiles:valid_recipes(Recipes) of
        false -> retinue_poe2_trade_query:error(invalid_trade_request);
        true ->
            case validate(maps:remove(<<"recipes">>, Request)) of
                {ok, Args} -> {ok, Args#{recipes => Recipes}};
                Error -> Error
            end
    end;
validate(#{<<"op">> := Op, <<"text">> := Text} = Request)
  when Op =:= <<"trade_item">>; Op =:= <<"trade_search">>; Op =:= <<"trade_predict">>;
       Op =:= <<"trade_restore">> ->
    case retinue_poe2_trade_item:parse(Text, #{}) of
        {ok, Parsed} ->
            Args = maps:with([<<"op">>, <<"text">>, <<"league">>, <<"status">>, <<"details">>,
                                   <<"rarity">>, <<"currency">>, <<"indexed">>, <<"item_level">>, <<"exchange">>, <<"variant">>,
                                   <<"sort">>, <<"sort_by">>, <<"base">>, <<"filters">>, <<"conditions">>, <<"refresh">>], Request),
            case {Parsed, Args} of
                {#{<<"rarity">> := <<"Currency">>}, #{<<"exchange">> := true}} ->
                    {ok, Args#{currency_item => Parsed}};
                _ -> {ok, Args}
            end;
        {error, Reason} -> retinue_poe2_trade_query:error(Reason)
    end;
validate(_) -> retinue_poe2_trade_query:error(invalid_trade_request).

valid_currencies(Currencies) ->
    lists:all(fun(C) -> is_binary(C) andalso byte_size(C) > 0 andalso byte_size(C) =< 128 end,
              Currencies) andalso length(lists:usort(Currencies)) =:= length(Currencies).

%% Resolve trade-site labels locally. Only a verified league reaches the
%% price service, and the ordinary trade worker is released before the fetch.
execute(#{<<"op">> := <<"trade_rates">>, <<"league">> := League,
          <<"currencies">> := [Quote | _] = Labels}, State) ->
    with_metadata([leagues], State, fun([Leagues], S1) ->
        case lists:any(fun(#{<<"id">> := Id}) -> Id =:= League end, Leagues) of
            false -> {retinue_poe2_trade_query:error(invalid_search_options), S1};
            true -> with_metadata([static], S1, fun([Catalog], S2) ->
                Names = retinue_poe2_exchange:currency_ids(Catalog, Labels),
                {{session_rates, League, Quote, Names}, S2}
            end)
        end
    end);
execute(#{<<"op">> := <<"market_share">>} = Request, State) ->
    case retinue_poe2_market_share:prepare(Request) of
        {ok, Direction, Kind, Rows} ->
            NeedStats = lists:any(fun
                (#{<<"market">> := #{<<"groups">> := [_|_]}}) -> true;
                (_) -> false
            end, Rows),
            Op = case Kind of market -> <<"market_search">>; exchange -> <<"exchange_search">> end,
            execute(#{<<"op">> => Op, <<"include_stats">> => NeedStats, share => {Direction, Rows}}, State);
        Error -> {Error, State}
    end;
execute(#{<<"op">> := <<"market_link">>, <<"url">> := Url}, State) ->
    case retinue_poe2_trade_link:decode(Url) of
        {ok, Kind, Draft} -> link_query(import, Kind, Draft, State);
        Error -> {Error, State}
    end;
execute(#{<<"op">> := <<"market_link">>, <<"market">> := Draft}, State) ->
    link_query(export, market, Draft, State);
execute(#{<<"op">> := <<"market_link">>, <<"exchange">> := Draft}, State) ->
    link_query(export, exchange, Draft, State);
execute(#{<<"op">> := Op} = Request, State)
  when Op =:= <<"exchange_catalog">>; Op =:= <<"exchange_search">> ->
    with_metadata([leagues, static], State, fun([Leagues, Catalog], Ready) ->
        Editor = fun() -> maps:merge(league_context(Leagues), retinue_poe2_exchange:editor(Catalog)) end,
        case Op of
            <<"exchange_catalog">> ->
                {{ok, Editor()}, Ready};
            <<"exchange_search">> ->
                Build = fun(R) -> retinue_poe2_exchange:build_market(R, Catalog, Leagues) end,
                market_request(exchange, Request, Leagues, Build, Editor, Ready)
        end
    end);
execute(#{<<"op">> := Op} = Request, State)
  when Op =:= <<"market_catalog">>; Op =:= <<"market_search">> ->
    with_metadata([leagues, items, filters, {market_stats, Request}], State,
                  fun([Leagues, Items, Options, Stats], Ready) ->
        Editor = fun() -> market_editor(Leagues, Items, Options, Stats) end,
        case Op of
            <<"market_catalog">> -> {{ok, Editor()}, Ready};
            <<"market_search">> ->
                Index = case Stats of
                    undefined -> #{};
                    _ -> maps:from_list([{Id, Row} || #{<<"id">> := Id} = Row <- Stats])
                end,
                Build = fun(R) -> retinue_poe2_trade_query:build_market(R, Items, Leagues, Options, Index) end,
                market_request(market, Request, Leagues, Build, Editor, Ready)
        end
    end);
execute(#{<<"op">> := <<"trade_leagues">>}, State) ->
    then(metadata(leagues, State), fun
        ({ok, Leagues, Next}) -> {{ok, league_context(Leagues)}, Next};
        ({error, Error, Next}) -> {{error, Error}, Next}
    end);
execute(#{<<"op">> := <<"trade_fetch">>, <<"search_id">> := Id, <<"offset">> := Offset}, State) ->
    fetch(Id, Offset, State);
execute(#{<<"op">> := <<"trade_predict">>} = Request, State) ->
    then(prepare(Request, State), fun
        ({ok, Item, Leagues, Next}) ->
            League = maps:get(<<"league">>, Request, undefined),
            case lists:any(fun(L) -> maps:get(<<"id">>, L) =:= League end, Leagues) of
                true when is_map_key(<<"exchange_id">>, Item) ->
                    {{overview, League, maps:get(<<"exchange_id">>, Item),
                      maps:get(<<"currency">>, Request, null)}, Next};
                true ->
                    Payload = maps:get(prediction_item, Item),
                    Input = case {maps:get(<<"details">>, Request, false), Payload} of
                        {true, M} when is_map(M) -> {details, M, maps:get(<<"modifiers">>, Item)};
                        _ -> Payload
                    end,
                    {{predict, League, Input}, Next};
                false -> {retinue_poe2_trade_query:error(invalid_league), Next}
            end;
        ({error, Error, Next}) -> {{error, Error}, Next}
    end);
execute(Request, State) ->
    then(prepare(Request, State), fun
        ({ok, Item, Leagues, Next}) ->
            then(search_options(Item, metadata_source(Request), Next), fun
                ({ok, Options, Ready}) ->
                    case maps:get(<<"op">>, Request) of
                        <<"trade_item">> -> {{ok, (league_context(Leagues))#{
                            <<"item">> => retinue_poe2_trade_profiles:configure(
                                maps:remove(prediction_item, Item), maps:get(recipes, Request, [])),
                            <<"prediction_available">> => maps:is_key(<<"exchange_id">>, Item)
                                orelse maps:get(prediction_item, Item) =/= undefined,
                            <<"search_options">> => Options}}, Ready};
                        <<"trade_search">> ->
                            case retinue_poe2_trade_query:build(Request, Item, Leagues, Options) of
                                {ok, Query} -> search(maps:get(<<"league">>, Request), Query,
                                                      maps:get(<<"refresh">>, Request, false), Ready);
                                Error -> {Error, Ready}
                            end;
                        <<"trade_restore">> ->
                            case retinue_poe2_trade_query:build(Request, Item, Leagues, Options) of
                                {ok, Query} ->
                                    Key = {maps:get(<<"league">>, Request), Query},
                                    restore_reply(cached_result(Key, Ready), Ready);
                                Error -> {Error, Ready}
                            end
                    end;
                ({error, cache_miss, Ready}) -> restore_reply(null, Ready);
                ({error, Error, Failed}) -> {{error, Error}, Failed}
            end);
        ({error, cache_miss, Next}) -> restore_reply(null, Next);
        ({error, Error, Next}) -> {{error, Error}, Next}
    end).

with_metadata([], State, Done) -> Done([], State);
with_metadata([Name | Rest], State, Done) ->
    Step = case Name of
        {market_stats, Request} -> market_stats(Request, State);
        _ -> metadata(Name, State)
    end,
    then(Step, fun
        ({ok, Value, Next}) ->
            with_metadata(Rest, Next, fun(Values, Ready) -> Done([Value | Values], Ready) end);
        ({error, Reason, Failed}) -> {{error, Reason}, Failed}
    end).

restore_reply(Result, State) ->
    {{ok, #{<<"results">> => Result,
            <<"auto_search_allowed">> => retinue_poe2_trade_http:automatic_allowed(
                maps:get(limits, State), now(State))}}, State}.

market_editor(Leagues, #{bases := Bases, uniques := Names}, Options, Stats) ->
    Rows = [#{<<"base">> => B} || B <- Bases] ++
           [#{<<"base">> => B, <<"name">> => N} || B <- Bases, N <- maps:get(B, Names, [])],
    Data = (league_context(Leagues))#{<<"items">> => Rows, <<"search_options">> => Options},
    case Stats of
        undefined -> Data;
        _ -> Data#{<<"stats">> => Stats}
    end.

%% The marker is private to this request. Both link directions go through the
%% ordinary catalog validators, but neither submits a search or reads its cache.
link_query(Direction, Kind, Draft, State) when is_map(Draft) ->
    Op = case Kind of market -> <<"market_search">>; exchange -> <<"exchange_search">> end,
    case validate(Draft#{<<"op">> => Op}) of
        {ok, Request} -> execute(Request#{link => Direction}, State);
        Error -> {Error, State}
    end;
link_query(_, _, _, State) -> {retinue_poe2_trade_query:error(invalid_trade_link), State}.

market_request(Kind, #{share := {Direction, Rows}}, Leagues, Build, Editor, State) ->
    League = maps:get(<<"league">>, league_context(Leagues)),
    Validate = fun(Draft) -> Build(Draft#{<<"league">> => League}) end,
    {retinue_poe2_market_share:convert(Direction, Kind, Rows, Validate, Editor), State};
market_request(Kind, Request, Leagues, Build, Editor, State) ->
    Criteria = link_league(Request, Leagues),
    market_result(Kind, Criteria, Build(Criteria), Editor, State).

%% A site URL has no authority over the player's selected league. Validate
%% against a catalog league, then let the companion choose its current one.
link_league(#{link := import} = Request, Leagues) ->
    Request#{<<"league">> => maps:get(<<"league">>, league_context(Leagues))};
link_league(Request, _) -> Request.

market_result(_, _, {error, _} = Error, _, State) -> {Error, State};
market_result(Kind, #{link := import} = Request, {ok, _}, Editor, State) ->
    Draft = maps:without([link, <<"op">>, <<"league">>], Request),
    {{ok, #{atom_to_binary(Kind) => Draft, <<"catalog">> => Editor()}}, State};
market_result(Kind, #{link := export, <<"league">> := League}, {ok, Query}, _, State) ->
    {retinue_poe2_trade_link:encode(Kind, League, Query), State};
market_result(_, Request, {ok, Query}, _, State) ->
    search(maps:get(<<"league">>, Request), Query, maps:get(<<"refresh">>, Request, false), State).

market_stats(#{link := import, <<"groups">> := [_|_]}, State) ->
    stat_rows(all, State);
market_stats(#{<<"include_stats">> := true}, State) ->
    stat_rows(all, State);
market_stats(#{<<"groups">> := [_|_] = Groups}, State) when length(Groups) =< 32 ->
    Ids = [Id || #{<<"filters">> := Rows} <- Groups, is_list(Rows), length(Rows) =< 32,
                 #{<<"id">> := Id} <- Rows],
    stat_rows(maps:from_keys(Ids, true), State);
market_stats(_, State) -> {ok, undefined, State}.

stat_rows(Selection, State) ->
    then(metadata(stats, State), fun
        ({ok, Catalog, Next}) ->
            {ok, retinue_poe2_trade_item:market_stats(Catalog, Selection), Next};
        (Error) -> Error
    end).

metadata_source(#{<<"op">> := <<"trade_restore">>}) -> cached;
metadata_source(_) -> upstream.

league_context(Leagues) ->
    Default = case Leagues of
        [#{<<"id">> := Id} | _] -> Id;
        [] -> <<>>
    end,
    #{<<"leagues">> => Leagues, <<"league">> => Default}.

parsed(#{currency_item := Item}, _, State) -> {ok, Item, #{}, State};
parsed(#{<<"text">> := Text}, Source, State) ->
    then(metadata(stats, Source, State), fun
        ({ok, Catalog, Next}) ->
            {ok, Item} = retinue_poe2_trade_item:parse(Text, Catalog),
            {ok, Item, retinue_poe2_pseudo:labels(Catalog), Next};
        (Error) -> Error
    end).

prepare(Request, State) ->
    Source = metadata_source(Request),
    then(metadata(leagues, Source, State), fun
        ({ok, Leagues, State1}) ->
            then(parsed(Request, Source, State1), fun
                ({ok, Item, Labels, State2}) ->
                    then(resolve_item(Item, Request, Source, State2), fun
                        ({ok, Exchange = #{<<"exchange_id">> := _}, State3}) ->
                            {ok, Exchange, Leagues, State3};
                        ({ok, Resolved, State3}) ->
                            enrich(Resolved, Labels, Source, Leagues, State3);
                        (Error) -> Error
                    end);
                (Error) -> Error
            end);
        (Error) -> Error
    end).

enrich(Item, Labels, Source, Leagues, State) ->
    Payload = retinue_poe2_prediction_item:build(Item),
    Input = Item#{pseudo_labels => Labels},
    Finish = fun(Prepared) ->
        {ok, Prepared#{prediction_item => Payload}, Leagues, State}
    end,
    case Source of
        cached ->
            Cached = maps:get(enrich_cached, State, fun retinue_poe2_catalog:enrich_cached/1),
            Finish(Cached(Input));
        upstream ->
            Enrich = maps:get(enrich, State, fun retinue_poe2_catalog:enrich/1),
            {await, fun() -> Enrich(Input) end, Finish, maps:get(limits, State)}
    end.

resolve_item(#{<<"rarity">> := <<"Currency">>, <<"base">> := Base} = Item,
             #{<<"exchange">> := true, <<"text">> := Text}, Source, State) ->
    then(metadata(static, Source, State), fun
        ({ok, Catalog, Next}) ->
            case maps:get(Base, Catalog, []) of
                [Id] -> {ok, retinue_poe2_exchange:item(Item, Text, Id), Next};
                _ -> resolve_base(Item, Source, Next)
            end;
        ({error, _, Next}) -> resolve_base(Item, Source, Next)
    end);
resolve_item(Item, _, Source, State) -> resolve_base(Item, Source, State).

search_options(#{<<"exchange_id">> := Id}, _, State) ->
    {ok, retinue_poe2_exchange:options(Id), State};
search_options(_, Source, State) -> metadata(filters, Source, State).

resolve_base(#{<<"rarity">> := <<"Unique">>, <<"unidentified">> := true,
               <<"name">> := <<>>, <<"base">> := Base} = Item, Source, State) ->
    then(metadata(items, Source, State), fun
        ({ok, #{uniques := ByBase}, Next}) ->
            Resolved = case maps:get(Base, ByBase, []) of
                [Name] -> Item#{<<"name">> => Name};
                [] -> Item#{<<"trade_unavailable">> => <<"not_in_trade_catalog">>};
                Names -> Item#{<<"variants">> => Names}
            end,
            {ok, Resolved, Next};
        (Error) -> Error
    end);
resolve_base(Item = #{<<"rarity">> := <<"Magic">>, <<"base">> := Name}, Source, State) ->
    then(metadata(items, Source, State), fun
        ({ok, #{bases := Bases}, Next}) ->
            Matches = [B || B <- Bases, string:find(<<" ", Name/binary, " ">>,
                                                   <<" ", B/binary, " ">>) =/= nomatch],
            Sorted = lists:reverse(lists:sort([{byte_size(B), B} || B <- Matches])),
            case Sorted of
                [{Size, _}, {Size, _} | _] -> failure(ambiguous_item_base, Next);
                [{_, Base} | _] -> {ok, Item#{<<"base">> => Base}, Next};
                [] -> failure(unknown_item_base, Next)
            end;
        (Error) -> Error
    end);
resolve_base(Item = #{<<"rarity">> := Rarity, <<"base">> := Base}, Source, State)
  when Rarity =:= <<"Currency">>; Rarity =:= <<"Quest">> ->
    then(metadata(items, Source, State), fun
        ({ok, #{bases := Bases}, Next}) ->
            Resolved = case lists:member(Base, Bases) of
                true -> Item;
                false -> Item#{<<"trade_unavailable">> => <<"not_in_trade_catalog">>}
            end,
            {ok, Resolved, Next};
        (Error) -> Error
    end);
resolve_base(Item, _, State) -> {ok, Item, State}.

metadata(Name, cached, State = #{cache := Cache}) ->
    case maps:get(Name, Cache, undefined) of
        #{data := Data} -> {ok, Data, State};
        _ -> {error, cache_miss, State}
    end;
metadata(Name, upstream, State) -> metadata(Name, State).

metadata(Name, State = #{cache := Cache}) ->
    Now = now(State),
    Old = maps:get(Name, Cache, #{}),
    case maps:get(expires, Old, 0) > Now of
        true -> {ok, maps:get(data, Old), State};
        false ->
            Path = <<"/api/trade2/data/", (atom_to_binary(Name))/binary>>,
            Headers = maps:get(headers, Old, #{}),
            then(http(metadata, get, Path, retinue_poe2_trade_http:validators(Headers), <<>>, State), fun
                ({ok, 304, NewHeaders, _, Next}) when is_map_key(data, Old) ->
                    store_metadata(Name, maps:get(data, Old), maps:merge(Headers, NewHeaders), Next);
                ({ok, 200, NewHeaders, Body, Next}) ->
                    case decode_metadata(Name, Body) of
                        {ok, Data} -> store_metadata(Name, Data, NewHeaders, Next);
                        {error, Reason} -> failure(Reason, Next)
                    end;
                ({ok, _, _, _, Next}) -> failure(invalid_metadata_response, Next);
                (Error) -> Error
            end)
    end.

store_metadata(Name, Data, Headers, State = #{cache := Cache}) ->
    Fresh = retinue_poe2_trade_http:freshness(Headers, now(State)),
    NextCache = case maps:get(store, Fresh) of
        true -> Cache#{Name => Fresh#{data => Data, headers => Headers}};
        false -> maps:remove(Name, Cache)
    end,
    {ok, Data, State#{cache => NextCache}}.

decode_metadata(Name, Body) ->
    try metadata_data(Name, json:decode(Body)) catch _:_ -> {error, invalid_metadata_response} end.
metadata_data(stats, Data) -> retinue_poe2_trade_item:catalog(Data);
metadata_data(static, Data) -> retinue_poe2_exchange:catalog(Data);
metadata_data(filters, Data) -> retinue_poe2_trade_query:options(Data);
metadata_data(leagues, #{<<"result">> := Rows}) ->
    Leagues = [maps:with([<<"id">>, <<"text">>], R) || R = #{<<"id">> := Id, <<"text">> := Text} <- Rows,
               is_binary(Id), byte_size(Id) > 0, byte_size(Id) =< 256, is_binary(Text),
               maps:get(<<"realm">>, R, <<"poe2">>) =:= <<"poe2">>],
    true = Leagues =/= [] andalso length(Leagues) =< 256,
    {ok, Leagues};
metadata_data(items, #{<<"result">> := Groups}) ->
    Bases = lists:usort([Type || G <- Groups, E <- maps:get(<<"entries">>, G),
                                Type <- [maps:get(<<"type">>, E, undefined)],
                                is_binary(Type), byte_size(Type) > 0, byte_size(Type) =< 256]),
    true = Bases =/= [],
    Pairs = [{Base, Name} || G <- Groups,
        #{<<"type">> := Base, <<"name">> := Name, <<"flags">> := #{<<"unique">> := true}}
            <- maps:get(<<"entries">>, G),
        is_binary(Base), is_binary(Name), byte_size(Name) > 0, byte_size(Name) =< 256],
    Uniques = maps:groups_from_list(fun({Base, _}) -> Base end,
        fun({_, Name}) -> Name end, lists:usort(Pairs)),
    {ok, #{bases => Bases, uniques => Uniques}}.

search(League, Query, Refresh, State) ->
    Key = {League, Query},
    case cached_result(Key, State) of
        Data when is_map(Data), Refresh =/= true ->
            {{ok, Data}, State};
        _ ->
            Kind = case Query of
                #{<<"engine">> := <<"new">>} -> <<"exchange">>;
                _ -> <<"search">>
            end,
            Path = <<"/api/trade2/", Kind/binary, "/poe2/", (uri_string:quote(League))/binary>>,
            then(http(search, post, Path, [], iolist_to_binary(json:encode(Query)), State), fun
                ({ok, 200, _, Body, Next}) ->
                    case decode(Body) of
                        {ok, Json} ->
                            case search_result(Kind, Json, League, Query) of
                                {ok, Data, Ids} ->
                                    Entry = #{data => Data, ids => Ids, pages => #{}, fresh => Refresh =:= true},
                                    {{ok, Data}, cache_result(Key, Entry, Next)};
                                Error -> {Error, Next}
                            end;
                        Error -> {Error, Next}
                    end;
                ({ok, _, _, _, Next}) -> {retinue_poe2_trade_query:error(invalid_search_response), Next};
                ({error, Error, Next}) -> {{error, Error}, Next}
            end)
    end.

search_result(<<"exchange">>, Json, League, Query) ->
    retinue_poe2_exchange:result(Json, League, Query);
search_result(_, Json, League, _) -> retinue_poe2_trade_query:search_result(Json, League).

search_entry(Id, #{results := Results}) ->
    Matches = [{Order, Key, Value} || {Key, #{order := Order, value := Value}} <- maps:to_list(Results),
        maps:get(<<"search_id">>, maps:get(data, Value)) =:= Id],
    case Matches of
        [] -> undefined;
        _ -> {_, Key, Entry} = lists:max(Matches), {Key, Entry}
    end.

fetch(Id, Offset, State) ->
    case search_entry(Id, State) of
        {Key, Entry} ->
            case maps:get(Offset, maps:get(pages, Entry), undefined) of
                undefined ->
                    case Offset < length(maps:get(ids, Entry)) of
                        true -> fetch_page(Key, Entry, Offset, State);
                        false -> {retinue_poe2_trade_query:error(invalid_fetch_offset), State}
                    end;
                Page -> {{ok, Page}, State}
            end;
        undefined -> {retinue_poe2_trade_query:error(search_expired), State}
    end.

fetch_page(Key = {League, _}, Entry = #{data := Data, ids := All, pages := Pages}, Offset, State) ->
    Ids = lists:sublist(All, Offset + 1, 10),
    Id = maps:get(<<"search_id">>, Data),
    Known = case maps:get(fresh, Entry, false) of
        true -> #{};
        false -> recent_details(League, Ids, State)
    end,
    Missing = [I || I <- Ids, not maps:is_key(I, Known)],
    then(fetch_details(Id, League, Missing, State), fun
        ({{ok, Fetched}, Next}) ->
            ById = maps:merge(Known, Fetched),
            Ordered = [Row || I <- Ids, #{} = Row <- [maps:get(I, ById, missing)]],
            After = Offset + length(Ids),
            Result = #{<<"search_id">> => Id, <<"offset">> => Offset, <<"listings">> => Ordered,
                       <<"next_offset">> => case After < length(All) of true -> After; false -> null end},
            Bounded = case map_size(Pages) >= 8 of
                true -> maps:remove(lists:min(maps:keys(Pages) -- [0]), Pages);
                false -> Pages
            end,
            Results = maps:get(results, Next),
            Cached = maps:get(Key, Results),
            Updated = Cached#{value => Entry#{pages => Bounded#{Offset => Result}}},
            {{ok, Result}, Next#{results => Results#{Key => Updated}}};
        (Error) -> Error
    end).

%% Only actual network observations extend reuse. Keep four ten-ID batches for
%% quick re-sorts, scoped to the league. A missing row supersedes an older quote.
recent_details(League, Ids, State) ->
    Now = now(State),
    Rows = lists:foldr(fun
        ({L, Time, Batch}, Acc) when L =:= League, Time =< Now, Now - Time < 60 ->
            maps:merge(Acc, maps:with(Ids, Batch));
        (_, Acc) -> Acc
    end, #{}, maps:get(recent_details, State, [])),
    maps:filter(fun(_, Row) -> is_map(Row) end, Rows).

fetch_details(_, _, [], State) -> {{ok, #{}}, State};
fetch_details(Id, League, Ids, State) ->
    Joined = iolist_to_binary(lists:join(<<",">>, Ids)),
    Path = <<"/api/trade2/fetch/", Joined/binary, "?query=",
             (uri_string:quote(Id))/binary, "&realm=poe2">>,
    then(http(fetch, get, Path, [], <<>>, State), fun
        ({ok, 200, _, Body, Next}) ->
            case decode(Body) of
                {ok, Json} ->
                    case retinue_poe2_trade_query:listings(Json) of
                        {ok, Rows} ->
                            Returned = maps:from_list([{maps:get(<<"id">>, R), R} || R <- Rows]),
                            Batch = maps:from_list([{I, maps:get(I, Returned, missing)} || I <- Ids]),
                            Recent = [{League, now(Next), Batch} | lists:sublist(maps:get(recent_details, Next, []), 3)],
                            {{ok, Batch}, Next#{recent_details => Recent}};
                        Error -> {Error, Next}
                    end;
                Error -> {Error, Next}
            end;
        ({ok, _, _, _, Next}) -> {retinue_poe2_trade_query:error(invalid_fetch_response), Next};
        ({error, Error, Next}) -> {{error, Error}, Next}
    end).

cached_result(Key, #{results := Results}) ->
    case maps:get(Key, Results, undefined) of
        #{value := #{data := Data, pages := Pages}} -> cached_pages(Data, Pages, []);
        _ -> null
    end.

cached_pages(#{<<"next_offset">> := null} = Data, _, []) -> Data;
cached_pages(Data = #{<<"next_offset">> := Offset}, Pages, Rows) ->
    case maps:get(Offset, Pages, undefined) of
        #{<<"listings">> := Listings, <<"next_offset">> := Next} ->
            cached_pages(Data#{<<"next_offset">> => Next}, Pages, [Listings | Rows]);
        _ -> Data#{<<"listings">> => lists:append(lists:reverse(Rows))}
    end.

cache_result(Key, Value, State = #{results := Results}) ->
    Bounded = case map_size(Results) >= 10 andalso not maps:is_key(Key, Results) of
        true -> [{_, Oldest} | _] = lists:sort([{maps:get(order, V), K} || {K, V} <- maps:to_list(Results)]),
                maps:remove(Oldest, Results);
        false -> Results
    end,
    State#{results => Bounded#{Key => #{order => erlang:unique_integer([monotonic]), value => Value}}}.

http(Group, Method, Path, Headers, Body, State = #{limits := Limits, http := HTTP}) ->
    Now = now(State),
    case retinue_poe2_trade_http:cooldown(Group, Limits, Now) of
        0 ->
            Spent = retinue_poe2_trade_http:spend(Group, Limits, Now),
            Work = fun() -> HTTP(Method, Path, Headers, Body) end,
            Resume = fun
                ({ok, Status, RawHeaders, Response}) ->
                    Safe = retinue_poe2_trade_http:headers(RawHeaders),
                    Observed = retinue_poe2_trade_http:observe(Group, Status, Safe, Spent, now(State)),
                    Next = State#{limits => Observed},
                    case Status of
                        N when N =:= 200; N =:= 304 -> {ok, Status, Safe, Response, Next};
                        429 -> {error, element(2, retinue_poe2_trade_query:error(rate_limited,
                                   retinue_poe2_trade_http:cooldown(Group, Observed, now(State)))), Next};
                        N when N =:= 401; N =:= 403 -> http_failure(anonymous_trade_unavailable, Group, Next);
                        N when N >= 500 -> http_failure(upstream_unavailable, Group, Next);
                        _ -> failure(trade_request_rejected, Next)
                    end;
                ({error, Reason}) -> failure(Reason, State#{limits => Spent})
            end,
            {await, Work, Resume, Spent};
        Seconds -> {error, element(2, retinue_poe2_trade_query:error(rate_limited, Seconds)), State}
    end.

http_failure(Reason, Group, State = #{limits := Limits}) ->
    case retinue_poe2_trade_http:cooldown(Group, Limits, now(State)) of
        0 -> failure(Reason, State);
        Seconds -> {error, element(2, retinue_poe2_trade_query:error(Reason, Seconds)), State}
    end.

decode(Body) ->
    try {ok, json:decode(Body)} catch _:_ -> retinue_poe2_trade_query:error(invalid_trade_response) end.
failure(Reason, State) -> {error, element(2, retinue_poe2_trade_query:error(Reason)), State}.
now(#{clock := Clock}) -> Clock().
