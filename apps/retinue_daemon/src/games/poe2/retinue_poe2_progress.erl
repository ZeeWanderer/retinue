-module(retinue_poe2_progress).
-export([observe/2, summary/1]).

-define(MINUTE, 60000).
-define(HOUR, 3600000).
%% Two missed 30-second heartbeats plus scheduling tolerance.
-define(MAX_GAP, 75000).

observe(#{<<"observed_at">> := Now, <<"stream">> := Stream,
          <<"process">> := #{<<"pid">> := Pid, <<"started">> := Start},
          <<"current">> := #{<<"scene">> := <<"in_game">>,
                             <<"player">> := #{<<"name">> := Name} = Player} = Current}, Previous) ->
    League = case Current of
        #{<<"social">> := #{<<"local">> := #{<<"league">> := L}}} -> L;
        _ -> undefined
    end,
    Key = {Stream, Pid, Start, Name, League},
    Window = case Previous of
        #{key := Key, last := Last} when Now >= Last, Now - Last =< ?MAX_GAP -> Previous;
        _ -> #{key => Key, start => Now, samples => []}
    end,
    advance(Window, Now, Player, maps:get(<<"area">>, Current, null));
observe(#{<<"observed_at">> := Now, <<"current">> := #{<<"scene">> := Scene}},
        #{last := Last} = Previous) when (Scene =:= <<"loading">> orelse Scene =:= <<"escape_menu">>),
                                        Now >= Last, Now - Last =< ?MAX_GAP ->
    Hidden = Previous#{summary => undefined, life => null},
    case Scene of
        <<"loading">> -> maps:remove(area, Hidden);
        _ -> Hidden
    end;
observe(_, _) -> undefined.

summary(#{summary := Summary}) -> Summary;
summary(undefined) -> undefined.

advance(Window, Now, Player, Area) ->
    Life = maps:get(<<"life">>, Player, null),
    Died = retinue_poe2_session:observed_death(maps:get(life, Window, null), Life),
    {Session, Totals} = totals(Window, Now, Player, Died),
    {Visit, Summary} = case Area of
        #{<<"change_key">> := Key, <<"name">> := Name} ->
            {Scope, CountDeath} = case maps:get(area, Window, undefined) of
                #{id := {Key, Name}} = Current -> {Current, Died};
                _ -> {#{id => {Key, Name}, start => Now}, false}
            end,
            {Updated, Stats} = totals(Scope, Now, Player, CountDeath),
            {Updated, Totals#{<<"area">> => Stats#{<<"change_key">> => Key}}};
        _ -> {undefined, Totals}
    end,
    {Samples, Progress} = pace(maps:get(samples, Window), Now, Player,
                               Summary#{<<"observed_at">> => Now}),
    Session#{last => Now, life => Life, area => Visit, samples => Samples, summary => Progress}.

totals(#{start := Start} = Scope, Now, Player, Died) ->
    Deaths = maps:get(deaths, Scope, 0) + case Died of true -> 1; false -> 0 end,
    Stats = #{<<"elapsed_seconds">> => (Now - Start) div 1000, <<"deaths">> => Deaths},
    {Next, WithXP} = delta(initial, <<"net_xp">>, maps:get(<<"experience">>, Player, null),
                           Scope#{deaths => Deaths}, Stats),
    delta(initial_gold, <<"net_gold">>, maps:get(<<"gold">>, Player, null), Next, WithXP).

%% Missing balances are not zero. Keep a known baseline across an unreadable sample.
delta(Key, Field, Value, Scope, Stats) when is_integer(Value) ->
    Base = maps:get(Key, Scope, Value),
    {Scope#{Key => Base}, Stats#{Field => Value - Base}};
delta(_, _, _, Scope, Stats) -> {Scope, Stats}.

pace(Samples, Now, #{<<"level">> := Level, <<"experience">> := XP}, Stats) when is_integer(XP) ->
    %% Keep minute anchors, not every game event. Include the latest reading
    %% in the calculation without letting frequent updates move the anchors.
    Recent = [{T, X} || {T, X} <- Samples, Now - T =< ?HOUR],
    Next = case Recent of
        [{Last, _} | _] when Now - Last < ?MINUTE -> Recent;
        _ -> [{Now, XP} | Recent]
    end,
    {Oldest, _} = lists:last(Next),
    Summary = case Now - Oldest of
        Elapsed when Elapsed >= ?MINUTE ->
            Low = lists:foldl(fun({_, X}, M) -> min(X, M) end, XP, Next),
            Gain = XP - Low,
            Rate = Stats#{<<"xp_per_hour">> => (Gain * ?HOUR) div Elapsed},
            case poe2_experience:remaining(Level, XP) of
                Remaining when is_integer(Remaining), Gain > 0 ->
                    Rate#{<<"eta_seconds">> => ceil(Remaining * Elapsed / (Gain * 1000))};
                _ -> Rate
            end;
        _ -> Stats
    end,
    {Next, Summary};
pace(_, _, _, Stats) -> {[], Stats}.
