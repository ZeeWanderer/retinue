-module(retinue_poe2_catalog).
-include_lib("kernel/include/file.hrl").
-define(TTL, 86400).
-behaviour(gen_server).
-export([start_link/0, start_link/1, enrich/1, enrich/2, enrich_cached/1, index/1, annotate/2]).
-export([load/1, clock/0, inspect_local/2, inspect/2]).
-export([init/1, handle_call/3, handle_cast/2, handle_info/2, terminate/2, code_change/3]).

start_link() -> start_link(#{}).
start_link(Options) ->
    case maps:get(name, Options, ?MODULE) of
        undefined -> gen_server:start_link(?MODULE, Options, []);
        Name -> gen_server:start_link({local, Name}, ?MODULE, Options, [])
    end.
enrich(Item) -> enrich(?MODULE, Item).
enrich(Server, Item) ->
    enrich(Server, Item, enrich).
enrich_cached(Item) -> enrich(?MODULE, Item, enrich_cached).
inspect_local(Item, Wait) ->
    try gen_server:call(?MODULE, {inspect, Item}, 200) of
        {loading, _} when not Wait -> Item#{<<"waystone_catalog">> => <<"loading">>};
        {loading, Reader} ->
            %% Only the follow-up request waits. Never block the catalog server
            %% or wait on a network refresh initiated by Evaluate.
            Ref = erlang:monitor(process, Reader),
            receive
                {'DOWN', Ref, process, Reader, _} ->
                    try gen_server:call(?MODULE, {cached_inspect, Item}, 200)
                    catch exit:_ -> Item end
            after 2000 ->
                erlang:demonitor(Ref, [flush]),
                Item
            end;
        Reply -> Reply
    catch exit:_ -> Item end.

inspect(Item = #{<<"item_class">> := <<"Waystones">>}, #{bases := Bases, mods := Mods} = Index) ->
    case maps:get(maps:get(<<"base">>, Item), Bases, []) of
        [#{<<"tags">> := Tags, <<"item_class">> := <<"Map">>}] ->
            Status = case maps:get(valid_until, Index, 0) > erlang:system_time(second) of
                true -> <<"ready">>;
                false -> <<"stale">>
            end,
            Input = maps:get(<<"modifiers">>, Item),
            Groups = lists:foldl(fun
                (#{<<"decorator">> := #{<<"group">> := G}}, Acc) -> maps:update_with(G, fun(N) -> N + 1 end, 1, Acc);
                (_, Acc) -> Acc
            end, #{}, Input),
            Rows = [waystone_row(Row, Groups, Tags, Mods) || Row <- Input],
            Item#{<<"waystone_catalog">> => Status, <<"modifiers">> => Rows};
        _ -> Item#{<<"waystone_catalog">> => <<"unknown_base">>}
    end;
inspect(Item, #{bases := Bases, mods := Mods}) ->
    case maps:get(maps:get(<<"base">>, Item), Bases, []) of
        [Base] ->
            Rows = [case tier(Row, Item, Base, [], Mods) of
                        undefined -> Row;
                        Info -> Row#{<<"tier_info">> => Info}
                    end || Row <- maps:get(<<"modifiers">>, Item)],
            Item#{<<"modifiers">> => Rows};
        _ -> Item
    end;
inspect(Item, undefined) -> Item.

waystone_row(#{<<"decorator">> := #{<<"affix">> := Kind, <<"name">> := Name,
                                    <<"group">> := G}} = Row, Groups, Tags, Mods) ->
    case lists:usort([maps:get(<<"type">>, M) || M <- matching_mods(Name, string:lowercase(Kind), Tags, Mods)]) of
        [Family] when is_binary(Family), Family =/= <<>> ->
            Resolved = Row#{<<"warning_id">> => Family, <<"resolution">> => <<"resolved">>},
            %% A compound modifier has no single comparable displayed roll.
            case maps:get(G, Groups) of
                1 -> retinue_poe2_trade_item:warning_roll(Resolved);
                _ -> Resolved
            end;
        [] -> Row;
        _ -> Row#{<<"resolution">> => <<"ambiguous">>}
    end;
waystone_row(Row, _, _, _) -> Row.

enrich(Server, Item, Mode) ->
    try gen_server:call(Server, {Mode, Item}, 5000)
    catch exit:_ -> retinue_poe2_trade_profiles:prepare(Item#{<<"ranking_status">> => <<"unavailable">>}) end.

init(Options) ->
    process_flag(trap_exit, true),
    {ok, #{loader => maps:get(loader, Options, fun ?MODULE:load/1),
           clock => maps:get(clock, Options, fun ?MODULE:clock/0),
           data => undefined, worker => undefined, waiters => [], refresh => undefined,
           timeout => maps:get(timeout, Options, 30000)}}.

handle_call({inspect, #{<<"item_class">> := <<"Waystones">>} = Item}, _, State = #{data := undefined}) ->
    Next = warm_local(State),
    case maps:get(local_read, Next, undefined) of
        Pid when is_pid(Pid) -> {reply, {loading, Pid}, Next};
        _ -> {reply, Item, Next}
    end;
handle_call({cached_inspect, Item}, _, State = #{data := Data}) ->
    {reply, inspect(Item, Data), State};
handle_call({inspect, Item}, _, State = #{data := Data}) ->
    {reply, inspect(Item, Data), warm_local(State)};
handle_call({enrich_cached, Item}, _, State = #{data := Data}) ->
    Reply = case Data of
        undefined -> unavailable(Item);
        _ -> annotate(Item, Data)
    end,
    {reply, Reply, State};
handle_call({enrich, Item}, From, State) ->
    Next = refresh(State),
    case maps:get(data, Next) of
        Data when is_map(Data) -> {reply, annotate(Item, Data), Next};
        undefined ->
            Waiters = maps:get(waiters, Next),
            case maps:get(worker, Next) =/= undefined andalso length(Waiters) < 16 of
                true -> {noreply, Next#{waiters => [{From, Item} | Waiters]}};
                false -> {reply, unavailable(Item), Next}
            end
    end;
handle_call(_, _, State) -> {reply, {error, unsupported_request}, State}.
handle_cast(_, State) -> {noreply, State}.

%% Inspect never refreshes upstream. Load the local index once, off the request
%% path, without overwriting a newer catalog from a concurrent Evaluate.
warm_local(State = #{data := undefined, worker := undefined}) when not is_map_key(local_read, State) ->
    Parent = self(),
    Pid = spawn_link(fun() ->
        Parent ! {local_index, self(), read_cache(cache_path())}
    end),
    State#{local_read => Pid};
warm_local(State) -> State.

refresh(State = #{worker := undefined, refresh := Refresh, loader := Loader, clock := Clock}) ->
    case Refresh =:= undefined orelse Clock() >= Refresh of
        true ->
            Parent = self(),
            {Pid, Ref} = spawn_opt(fun() -> Parent ! {catalog_loaded, self(), Loader(Parent)} end, [link, monitor]),
            Timer = erlang:send_after(maps:get(timeout, State), self(), {load_timeout, Pid}),
            State#{worker => {Pid, Ref}, timer => Timer};
        false -> State
    end;
refresh(State) -> State.

handle_info({local_index, Pid, {ok, Data}}, State = #{local_read := Pid, data := undefined}) ->
    {noreply, State#{data => Data, local_read => done}};
handle_info({'EXIT', Pid, _}, State = #{local_read := Pid}) ->
    {noreply, State#{local_read => done}};
handle_info({catalog_cached, Pid, Data}, State = #{worker := {Pid, _}}) ->
    reply_waiters(State, fun(Item) -> annotate(Item, Data) end),
    {noreply, State#{data => Data, waiters => []}};
handle_info({catalog_loaded, Pid, {ok, Data, Source}}, State = #{worker := {Pid, _}, clock := Clock}) ->
    finish_worker(State),
    reply_waiters(State, fun(Item) -> annotate(Item, Data) end),
    Delay = case Source of stale -> 300; _ -> 3600 end,
    {noreply, State#{data => Data, worker => undefined, waiters => [], refresh => Clock() + Delay}};
handle_info({catalog_loaded, Pid, Error}, State = #{worker := {Pid, _}}) -> failed(Error, State);
handle_info({'DOWN', Ref, process, Pid, Reason}, State = #{worker := {Pid, Ref}}) -> failed(Reason, State);
handle_info({load_timeout, Pid}, State = #{worker := {Pid, _}}) ->
    exit(Pid, kill),
    {noreply, State};
handle_info(_, State) -> {noreply, State}.

finish_worker(#{worker := {_, Ref}, timer := Timer}) ->
    erlang:demonitor(Ref, [flush]),
    erlang:cancel_timer(Timer).

failed(Reason, State = #{clock := Clock}) ->
    finish_worker(State),
    logger:warning("poe2 ranking catalog unavailable: ~p", [Reason]),
    reply_waiters(State, fun unavailable/1),
    {noreply, State#{worker => undefined, waiters => [], refresh => Clock() + 300}}.

reply_waiters(#{waiters := Waiters}, Reply) ->
    lists:foreach(fun({From, Item}) -> gen_server:reply(From, Reply(Item)) end, Waiters).
unavailable(Item) -> retinue_poe2_trade_profiles:prepare(Item#{<<"ranking_status">> => <<"unavailable">>}).
terminate(_, #{worker := {Pid, _}}) -> exit(Pid, shutdown), ok;
terminate(_, _) -> ok.
code_change(_, State, _) ->
    Defaults = #{loader => fun ?MODULE:load/1, clock => fun ?MODULE:clock/0},
    {ok, maps:fold(fun(Key, Default, Acc) ->
        case erlang:fun_info(maps:get(Key, Acc), module) of
            {module, ?MODULE} -> Acc#{Key => Default};
            _ -> Acc
        end
    end, State, Defaults)}.

clock() -> erlang:monotonic_time(second).

cache_path() -> retinue_paths:game_file(cache, poe2, "trade/enrichment.json").

read_cache(Cache) ->
    case file:read_file(Cache) of
        {ok, Cached} ->
            case decode(Cached) of
                {ok, Data} -> {ok, dated(Cache, Data)};
                Error -> Error
            end;
        Error -> Error
    end.

dated(Cache, Data) ->
    case file:read_file_info(Cache, [{time, posix}]) of
        {ok, #file_info{mtime = Modified}} -> Data#{valid_until => Modified + ?TTL};
        _ -> Data
    end.

load(Parent) ->
    Cache = cache_path(),
    case read_cache(Cache) of
        {ok, Data0} -> Parent ! {catalog_cached, self(), Data0};
        _ -> ok
    end,
    case retinue_data_cache:load(#{cache => Cache, ttl => ?TTL,
                                  fetch_fun => fun fetch/0, decode_fun => fun decode/1}) of
        {ok, Data, Source} -> {ok, dated(Cache, Data), Source};
        Error ->
            case file:read_file(Cache) of
                {ok, Bytes} ->
                    case decode(Bytes) of
                        {ok, Data} ->
                            logger:warning("poe2 ranking catalog refresh failed; using cached data: ~p", [Error]),
                            {ok, Data, stale};
                        _ -> Error
                    end;
                _ -> Error
            end
    end.

fetch() ->
    try
        Files = [{<<"bases">>, <<"base_items.min.json">>}, {<<"mods">>, <<"mods.min.json">>},
                 {<<"stats">>, <<"stat_translations/stat_descriptions.min.json">>}],
        Data = maps:from_list([{Key, fetch_file(File)} || {Key, File} <- Files]),
        {ok, iolist_to_binary(json:encode(Data#{<<"schema">> => 1}))}
    catch throw:Reason -> {error, Reason} end.

fetch_file(File) ->
    case retinue_poe2_trade_http:data(<<"/poe2/", File/binary>>) of
        {ok, 200, _, Bytes} ->
            try json:decode(Bytes)
            catch _:_ -> throw({invalid_catalog_json, File}) end;
        {ok, Status, _, _} -> throw({catalog_http_status, File, Status});
        {error, Reason} -> throw({catalog_fetch_failed, File, Reason})
    end.

decode(Bytes) when byte_size(Bytes) =< 64 * 1024 * 1024 ->
    try
        #{<<"schema">> := 1} = Data = json:decode(Bytes),
        index(Data)
    catch _:_ -> {error, invalid_ranking_catalog} end;
decode(_) -> {error, catalog_too_large}.

index(#{<<"bases">> := Bases, <<"mods">> := Mods, <<"stats">> := Stats}) ->
    try
        true = is_map(Bases) andalso map_size(Bases) > 0 andalso map_size(Bases) =< 100000,
        true = is_map(Mods) andalso map_size(Mods) > 0 andalso map_size(Mods) =< 100000,
        true = is_list(Stats) andalso length(Stats) > 0 andalso length(Stats) =< 100000,
        BaseIndex = lists:foldl(fun(Base, Acc) ->
            Name = maps:get(<<"name">>, Base),
            add(Name, maps:with([<<"item_class">>, <<"tags">>], Base), Acc)
        end, #{}, maps:values(Bases)),
        StatIndex = lists:foldl(fun(#{<<"ids">> := Ids} = Stat, Acc) ->
            lists:foldl(fun(#{<<"id">> := Id}, A) -> add(Id, Ids, A) end, Acc,
                        maps:get(<<"trade_stats">>, Stat, []))
        end, #{}, Stats),
        ModIndex = maps:fold(fun(_, Mod, Acc) ->
            case Mod of
                #{<<"generation_type">> := Type, <<"name">> := Name,
                  <<"stats">> := [_ | _], <<"spawn_weights">> := [_ | _],
                  <<"type">> := Family, <<"required_level">> := _}
                  when Type =:= <<"prefix">>; Type =:= <<"suffix">> ->
                    case maps:get(<<"is_essence_only">>, Mod, false) of
                        true -> Acc;
                        false ->
                            Compact = maps:with([<<"type">>, <<"name">>, <<"stats">>,
                                <<"required_level">>, <<"spawn_weights">>, <<"generation_type">>], Mod),
                            add({name, Name}, Compact, add({family, Family}, Compact, Acc))
                    end;
                _ -> Acc
            end
        end, #{}, Mods),
        {ok, #{bases => BaseIndex, stats => StatIndex, mods => ModIndex}}
    catch _:_ -> {error, invalid_ranking_catalog} end;
index(_) -> {error, invalid_ranking_catalog}.

add(Key, Value, Map) -> Map#{Key => lists:usort([Value | maps:get(Key, Map, [])])}.

matching_mods(Name, Affix, Tags, Mods) ->
    [M || M <- maps:get({name, Name}, Mods, []),
          maps:get(<<"generation_type">>, M) =:= Affix, available(M, Tags)].

annotate(Item, #{bases := Bases, stats := Stats, mods := Mods}) ->
    Base = case maps:get(maps:get(<<"base">>, Item), Bases, []) of [B] -> B; _ -> #{} end,
    Rows = [annotate_row(Row, Item, Base, Stats, Mods) || Row <- maps:get(<<"modifiers">>, Item)],
    Category = case retinue_poe2_trade_profiles:category(maps:get(<<"item_class">>, Item, null)) of
        null -> retinue_poe2_trade_profiles:category(maps:get(<<"item_class">>, Base, null));
        Known -> Known
    end,
    retinue_poe2_trade_profiles:prepare(Item#{<<"modifiers">> => Rows,
        <<"category">> => Category, <<"ranking_status">> => <<"ready">>}).

annotate_row(#{<<"supported">> := true, <<"id">> := Id} = Row, Item, Base, Stats, Mods) ->
    Matches = lists:usort(lists:append([maps:get(Key, Stats, [])
        || Key <- binary:split(Id, <<",">>, [global])])),
    Ids = case Matches of [Known = [_ | _]] -> Known; _ -> [] end,
    Enriched = case Ids of [] -> Row; _ -> Row#{<<"internal_ids">> => Ids} end,
    case tier(Row, Item, Base, Ids, Mods) of
        undefined -> Enriched;
        Tier -> Enriched#{<<"tier_info">> => Tier}
    end;
annotate_row(Row, _, _, _, _) -> Row.

tier(#{<<"decorator">> := #{<<"name">> := Name, <<"tier">> := Current} = Decorator},
     Item, Base, Ids, Mods) ->
    Tags = maps:get(<<"tags">>, Base, []),
    Affix = string:lowercase(maps:get(<<"affix">>, Decorator, <<>>)),
    Matches = [M || M <- matching_mods(Name, Affix, Tags, Mods),
        (Ids =:= [] orelse maps:get(<<"id">>, hd(maps:get(<<"stats">>, M))) =:= hd(Ids))],
    case lists:usort([maps:get(<<"type">>, M) || M <- Matches]) of
        [Family] ->
            Levels = lists:usort([maps:get(<<"required_level">>, M)
                || M <- maps:get({family, Family}, Mods), available(M, Tags),
                   maps:get(<<"generation_type">>, M) =:= Affix]),
            Count = max(length(Levels), Current),
            Available = length([L || L <- Levels, L =< maps:get(<<"item_level">>, Item, 0)]),
            #{<<"current">> => Current, <<"count">> => Count,
              <<"max">> => min(1 + max(Count - Available, 0), Current)};
        _ when Current =:= 1 -> #{<<"current">> => 1, <<"count">> => 1, <<"max">> => 1};
        _ -> #{<<"current">> => Current}
    end;
tier(_, _, _, _, _) -> undefined.

available(Mod, Tags) ->
    Weights = [W || #{<<"tag">> := Tag, <<"weight">> := W} <- maps:get(<<"spawn_weights">>, Mod),
                    lists:member(Tag, Tags)],
    case Weights of [W | _] -> W > 0; [] -> false end.
