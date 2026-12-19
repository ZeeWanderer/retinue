-module(retinue_poe2_service_eunit).
-include_lib("eunit/include/eunit.hrl").
-include_lib("kernel/include/file.hrl").
-import(retinue_poe2_fixture, [sample/1, with_snapshot/2, with_player/2, waiting/1, failed/1]).

session_test_() ->
    {foreach, fun setup/0, fun cleanup/1,
     [fun(Context) -> fun() -> Test(Context) end end || Test <-
         [fun projection_and_retry/1, fun changes/1, fun heartbeat/1, fun persistence/1,
          fun subscriptions/1, fun failed_persistence/1, fun unknown_is_not_zero/1,
          fun death_requires_continuity/1, fun history_bound/1, fun cache_validation/1,
          fun health_requires_current_producer/1, fun social_observation/1,
          fun experience_recovery/1, fun progress_receipts/1, fun progress_continuity/1,
          fun progress_window/1, fun progress_visits/1, fun progress_history/1, fun entity_observation/1,
          fun monster_death_requires_continuity/1]]}.

receipt(Sample) -> receipt(Sample, false).
receipt(Sample, Reset) ->
    Request = #{<<"op">> => <<"publish">>, <<"dataset">> => <<"session">>,
                <<"data">> => Sample, <<"reset_progress">> => Reset},
    retinue_poe2_service:request(Request, #{progress => true}).

progress_receipts(Root) ->
    ?assertMatch({ok, #{<<"progress">> := #{<<"elapsed_seconds">> := 0}}}, receipt(sample(1))),
    {ok, #{<<"unchanged">> := true, <<"progress">> := Warm}} = receipt(sample(31)),
    ?assertNot(maps:is_key(<<"xp_per_hour">>, Warm)),
    Next = with_player(sample(61), #{<<"level">> => 3, <<"experience">> => 1800}),
    Temp = filename:join(Root, "session.json.tmp"),
    ok = file:make_dir(Temp),
    ?assertMatch({error, {session_persistence_failed, _}}, receipt(Next, true)),
    ok = file:del_dir(Temp),
    {ok, #{<<"progress">> := Gain}} = receipt(Next),
    ?assertMatch(#{<<"xp_per_hour">> := 72000, <<"elapsed_seconds">> := 60,
                   <<"eta_seconds">> := 100, <<"net_xp">> := 1200}, Gain),
    ?assertMatch({ok, #{<<"unchanged">> := true, <<"progress">> := Gain}}, receipt(Next, true)),
    ?assertNot(maps:is_key(<<"progress">>, retinue_poe2_service:status())),
    {ok, #{<<"progress">> := Reset}} = receipt(Next#{<<"sequence">> => 62}, true),
    ?assertMatch(#{<<"net_xp">> := 0, <<"elapsed_seconds">> := 0}, Reset),
    ?assertNot(maps:is_key(<<"xp_per_hour">>, Reset)),
    ?assertMatch({ok, #{<<"revision">> := _}}, publish(sample(63))),
    {ok, Plain} = publish(sample(64)),
    ?assertNot(maps:is_key(<<"progress">>, Plain)).

progress_continuity(_) ->
    {ok, _} = receipt(sample(1)),
    {ok, Hidden} = receipt(with_snapshot(sample(31), #{<<"scene">> => <<"loading">>})),
    ?assertNot(maps:is_key(<<"progress">>, Hidden)),
    {ok, #{<<"progress">> := Loss}} = receipt(with_player(sample(61), #{<<"experience">> => 550})),
    ?assertMatch(#{<<"net_xp">> := -50, <<"xp_per_hour">> := 0}, Loss),
    ?assertNot(maps:is_key(<<"eta_seconds">>, Loss)),
    {ok, #{<<"progress">> := Recovery}} = receipt(sample(121)),
    ?assertMatch(#{<<"net_xp">> := 0, <<"xp_per_hour">> := 1500}, Recovery),
    {ok, #{<<"progress">> := Missing}} = receipt(with_player(sample(122), #{<<"experience">> => 1})),
    ?assertNot(maps:is_key(<<"net_xp">>, Missing)),
    ?assertNot(maps:is_key(<<"xp_per_hour">>, Missing)),
    {ok, #{<<"progress">> := Resumed}} = receipt(sample(123)),
    ?assertMatch(#{<<"elapsed_seconds">> := 122, <<"net_xp">> := 0}, Resumed),
    ?assertNot(maps:is_key(<<"xp_per_hour">>, Resumed)),
    lists:foreach(fun(S) ->
        {ok, #{<<"progress">> := Fresh}} = receipt(S),
        ?assertMatch(#{<<"net_xp">> := 0, <<"elapsed_seconds">> := 0}, Fresh)
    end, [sample(204), (sample(205))#{<<"observed_at">> => 203000},
          with_player(sample(206), #{<<"name">> => <<"Another">>}),
          sample(207), (sample(208))#{<<"process">> => (retinue_poe2_fixture:process())#{<<"started">> => 99}},
          sample(209), (sample(210))#{<<"stream">> => <<"new">>},
          with_snapshot((sample(211))#{<<"stream">> => <<"new">>},
            #{<<"social">> => #{<<"local">> => #{<<"character">> => <<"ExampleCharacter">>,
                <<"league">> => <<"Another">>, <<"account">> => <<"A">>}, <<"party">> => []}})]).

progress_visits(_) ->
    {ok, _} = receipt(sample(1)),
    Unknown = with_player(sample(2), #{<<"gold">> => null, <<"life">> => null}),
    {ok, #{<<"progress">> := Partial}} = receipt(Unknown),
    ?assertNot(maps:is_key(<<"net_gold">>, Partial)),
    Down = fun(N) -> with_player(sample(N), #{<<"life">> => 0, <<"gold">> => 12}) end,
    {ok, #{<<"progress">> := Recovered}} = receipt(Down(3)),
    ?assertMatch(#{<<"deaths">> := 0, <<"net_gold">> := -30}, Recovered),
    {ok, _} = receipt(sample(4)),
    {ok, #{<<"progress">> := Death}} = receipt(Down(5)),
    ?assertMatch(#{<<"deaths">> := 1, <<"area">> := #{<<"deaths">> := 1}}, Death),
    ?assertMatch({ok, #{<<"progress">> := Death}}, receipt(Down(5))),
    {ok, _} = receipt(sample(6)),
    {ok, _} = receipt(with_snapshot(sample(7), #{<<"scene">> => <<"loading">>})),
    {ok, #{<<"progress">> := Return}} = receipt(Down(8)),
    ?assertMatch(#{<<"elapsed_seconds">> := 7, <<"net_gold">> := -30, <<"deaths">> := 1,
                   <<"activity">> := #{<<"completed">> := 1, <<"field_seconds">> := 6,
                     <<"recent">> := [#{<<"elapsed_seconds">> := 6, <<"net_gold">> := 0,
                                       <<"deaths">> := 1, <<"name">> := <<"The Riverbank">>}]},
                   <<"area">> := #{<<"elapsed_seconds">> := 0, <<"deaths">> := 0,
                                   <<"net_gold">> := 0, <<"change_key">> := 7}}, Return),
    Visit = with_snapshot(sample(9), #{<<"area">> => #{<<"change_key">> => 8,
        <<"name">> => <<"Clearfell">>, <<"in_town">> => true}}),
    {ok, #{<<"progress">> := Changed}} = receipt(Visit),
    ?assertMatch(#{<<"deaths">> := 1, <<"area">> := #{<<"change_key">> := 8,
                   <<"elapsed_seconds">> := 0}}, Changed),
    {ok, #{<<"progress">> := Reset}} = receipt(sample(10), true),
    ?assertMatch(#{<<"deaths">> := 0, <<"net_gold">> := 0, <<"elapsed_seconds">> := 0,
                   <<"activity">> := #{<<"completed">> := 0, <<"recent">> := []}}, Reset).

progress_history(_) ->
    Visit = fun(N) ->
        Area = #{<<"change_key">> => N, <<"name">> => <<"Visit">>, <<"in_town">> => N rem 2 =:= 0},
        S = with_snapshot(sample(N), #{<<"area">> => Area}),
        S#{<<"observed_at">> => N * 500}
    end,
    lists:foreach(fun(N) -> {ok, _} = receipt(Visit(N)) end, lists:seq(1, 20)),
    {ok, #{<<"progress">> := Progress}} = receipt(Visit(21)),
    {ok, #{<<"progress">> := Progress}} = receipt(Visit(21)),
    #{<<"activity">> := #{<<"field_seconds">> := 5, <<"town_seconds">> := 5,
                          <<"completed">> := 20, <<"recent">> := Recent}} = Progress,
    ?assertEqual(lists:seq(20, 9, -1), [maps:get(<<"change_key">>, V) || V <- Recent]),
    {ok, _} = receipt(with_snapshot(sample(22), #{<<"scene">> => <<"loading">>})),
    {ok, _} = receipt(with_snapshot(sample(23), #{<<"scene">> => <<"loading">>})),
    {ok, #{<<"progress">> := Return}} = receipt(sample(24)),
    ?assertMatch(#{<<"activity">> := #{<<"completed">> := 21, <<"field_seconds">> := 16}}, Return),
    {ok, #{<<"progress">> := Next}} = receipt(with_player(sample(25), #{<<"name">> => <<"Other">>})),
    ?assertMatch(#{<<"activity">> := #{<<"completed">> := 0, <<"recent">> := []}}, Next).

progress_window(_) ->
    Fold = fun(N, Window) ->
        S = with_player(sample(N * 60 + 1), #{<<"experience">> => 600 + N}),
        retinue_poe2_progress:observe(S#{<<"current">> => maps:get(<<"snapshot">>, S)}, Window)
    end,
    Window = lists:foldl(Fold, undefined, lists:seq(0, 180)),
    ?assertMatch(#{<<"net_xp">> := 180, <<"xp_per_hour">> := 60},
                 retinue_poe2_progress:summary(Window)),
    ?assertEqual(61, length(maps:get(samples, Window))),
    ?assertEqual(undefined, poe2_experience:remaining(100, 4250334444)).

experience_recovery(_) ->
    ?assert(poe2_experience:valid(1, 0)),
    ?assert(poe2_experience:valid(26, 2817596)),
    ?assertNot(poe2_experience:valid(26, 2984677)),
    ?assert(poe2_experience:valid(100, 4250334444)),
    ?assertNot(poe2_experience:valid(100, 4250334445)),
    ?assertMatch({ok, _}, publish(sample(1))),
    Bad = with_player(sample(2), #{<<"experience">> => 3513149700}),
    ?assertMatch({ok, _}, publish(Bad)),
    ?assertEqual([], at_sequence(2)),
    restart(),
    #{<<"current">> := #{<<"player">> := Player, <<"issues">> := Issues}} = retinue_poe2_service:status(),
    ?assertNot(maps:is_key(<<"experience">>, Player)),
    ?assertEqual(42, maps:get(<<"gold">>, Player)),
    ?assertMatch([#{<<"field">> := <<"experience">>}], Issues),
    Missing = with_snapshot(sample(3), #{<<"player">> => Player, <<"issues">> => Issues}),
    ?assertMatch({ok, _}, publish(Missing)),
    ?assertMatch({ok, _}, publish(sample(4))),
    ?assertMatch([#{<<"kind">> := <<"xp">>, <<"from">> := null, <<"to">> := 600}], at_sequence(4)).

entities(Life) ->
    #{<<"tree">> => 16#100000, <<"area_key">> => 7, <<"count">> => 2,
      <<"unique_monsters">> => [#{<<"id">> => 3, <<"address">> => 16#110000,
                                   <<"name">> => <<"Example Unique">>, <<"life">> => Life}]}.

entity_sample(N, Entities) -> with_snapshot(sample(N), #{<<"entities">> => Entities}).

entity_observation(_) ->
    ?assertMatch({ok, _}, publish(entity_sample(1, entities(100)))),
    ?assertMatch({ok, _}, publish(entity_sample(2, entities(0)))),
    [Death] = [E || #{<<"kind">> := <<"unique_monster_death">>} = E <- at_sequence(2)],
    ?assertMatch(#{<<"from">> := 100, <<"to">> := 0, <<"id">> := 3,
                   <<"name">> := <<"Example Unique">>}, Death),
    ?assertNot(maps:is_key(<<"killer">>, Death)),
    restart(),
    ?assert(lists:member(Death, retinue_poe2_service:events())),
    ?assertMatch({ok, _}, publish(entity_sample(3, entities(0)))),
    ?assertEqual([], at_sequence(3)),
    [Monster] = maps:get(<<"unique_monsters">>, entities(1)),
    lists:foreach(fun(Bad) ->
        ?assertEqual({error, invalid_session_sample}, publish(entity_sample(4, Bad)))
    end, [(entities(1))#{<<"count">> => 4097},
          (entities(1))#{<<"tree">> => 1},
          (entities(1))#{<<"unique_monsters">> => [Monster, Monster]},
          (entities(1))#{<<"unique_monsters">> => [Monster#{<<"id">> => 16#40000001}]},
          entities(-1)]).

monster_death_requires_continuity(_) ->
    Changes = [
        fun(S) -> S#{<<"observed_at">> => maps:get(<<"observed_at">>, S) + 100000} end,
        fun(S) -> S#{<<"stream">> => <<"reloaded">>} end,
        fun(S) -> S#{<<"process">> => (maps:get(<<"process">>, S))#{<<"started">> => 2}} end,
        fun(S) -> with_player(S, #{<<"name">> => <<"Other">>}) end,
        fun(S) -> with_snapshot(S, #{<<"entities">> => (entities(0))#{<<"tree">> => 16#120000}}) end,
        fun(S) -> with_snapshot(S, #{<<"entities">> => (entities(0))#{<<"area_key">> => 9}}) end,
        fun(S) ->
            [M] = maps:get(<<"unique_monsters">>, entities(0)),
            with_snapshot(S, #{<<"entities">> => (entities(0))#{
                <<"unique_monsters">> => [M#{<<"address">> => 16#120000}]}})
        end],
    Next = lists:foldl(fun(Change, N) ->
        ?assertMatch({ok, _}, publish(entity_sample(N, entities(100)))),
        ?assertMatch({ok, _}, publish(Change(entity_sample(N + 1, entities(0))))),
        ?assertNot(lists:member(<<"unique_monster_death">>, kinds(at_sequence(N + 1)))),
        N + 2
    end, 1, Changes),
    Gaps = [fun retinue_poe2_fixture:waiting/1, fun retinue_poe2_fixture:failed/1,
            fun(N) -> entity_sample(N, null) end,
            fun(N) -> entity_sample(N, (entities(1))#{<<"unique_monsters">> => []}) end,
            fun(N) -> with_snapshot(entity_sample(N, null), #{<<"scene">> => <<"loading">>,
                <<"states">> => [<<"AreaLoadingState">>], <<"player">> => null}) end],
    lists:foldl(fun(Gap, N) ->
        ?assertMatch({ok, _}, publish(entity_sample(N, entities(100)))),
        ?assertMatch({ok, _}, publish(Gap(N + 1))),
        ?assertMatch({ok, _}, publish(entity_sample(N + 2, entities(0)))),
        ?assertNot(lists:member(<<"unique_monster_death">>, kinds(at_sequence(N + 2)))),
        N + 3
    end, Next, Gaps).

social_observation(_) ->
    Identity = #{<<"character">> => <<"ExampleCharacter">>,
                 <<"account">> => <<"Example#1234">>, <<"league">> => <<"Standard">>},
    Member = Identity#{<<"class_id">> => 3, <<"level">> => 2},
    Social = #{<<"local">> => Identity, <<"party">> => [Member]},
    Sample = with_snapshot(sample(1), #{<<"social">> => Social}),
    ?assertMatch({ok, _}, publish(Sample)),
    ?assertEqual(Social, maps:get(<<"social">>, maps:get(<<"current">>, retinue_poe2_service:status()))),
    restart(),
    ?assertEqual(Social, maps:get(<<"social">>, maps:get(<<"current">>, retinue_poe2_service:status()))),
    lists:foreach(fun(Bad) ->
        ?assertEqual({error, invalid_session_sample}, publish(with_snapshot(sample(2), #{<<"social">> => Bad})))
    end, [Social#{<<"local">> => Identity#{<<"character">> => <<"SomeoneElse">>}},
          Social#{<<"party">> => [Member, Member]},
          Social#{<<"party">> => [Member#{<<"level">> => 0}]},
          Social#{<<"local">> => Identity#{<<"account">> => <<>>}}]),
    Failed = with_snapshot(sample(2), #{<<"social">> => null,
        <<"issues">> => [#{<<"field">> => <<"social">>, <<"reason">> => <<"unreadable">>}]}),
    ?assertMatch({ok, _}, publish(Failed)),
    ?assertEqual(null, maps:get(<<"social">>, maps:get(<<"current">>, retinue_poe2_service:status()))).

health_requires_current_producer(_) ->
    Producer = spawn(fun() -> receive stop -> ok end end),
    Monitor = monitor(process, Producer),
    Request = #{<<"op">> => <<"publish">>, <<"dataset">> => <<"session">>, <<"data">> => sample(1)},
    ?assertMatch({ok, _}, retinue_poe2_service:request(Request, #{connection => Producer, version => <<"test">>})),
    ?assertMatch(#{<<"receipt">> := #{<<"connected">> := true}}, retinue_poe2_service:health()),
    Producer ! stop,
    receive {'DOWN', Monitor, process, Producer, normal} -> ok after 1000 -> error(timeout) end,
    ?assertMatch(#{<<"receipt">> := #{<<"connected">> := false}}, retinue_poe2_service:health()),
    restart(),
    ?assertMatch(#{<<"receipt">> := Receipt} when map_size(Receipt) =:= 0, retinue_poe2_service:health()).

setup() ->
    Root = "/tmp/retinue-poe2-" ++ os:getpid() ++ "-" ++
           integer_to_list(erlang:unique_integer([positive])),
    Path = filename:join(Root, "session.json"),
    application:set_env(retinue_daemon, poe2_session_file, Path),
    {ok, _} = retinue_poe2_service:start_link(),
    Root.

cleanup(Root) ->
    gen_server:stop(retinue_poe2_service),
    application:unset_env(retinue_daemon, poe2_session_file),
    file:del_dir_r(Root).

publish(Data) -> retinue_poe2_service:request(
    #{<<"op">> => <<"publish">>, <<"dataset">> => <<"session">>, <<"data">> => Data}).

projection_and_retry(_) ->
    Sample = sample(1),
    ?assertMatch({ok, #{<<"revision">> := 1}}, publish(Sample)),
    Status = retinue_poe2_service:status(),
    ?assertEqual(maps:get(<<"snapshot">>, Sample), maps:get(<<"current">>, Status)),
    ?assertEqual(2, maps:get(<<"schema">>, Status)),
    ?assertEqual([<<"state">>, <<"area">>, <<"character">>, <<"xp">>, <<"level">>,
                  <<"gold">>, <<"panel">>], kinds(retinue_poe2_service:events())),
    lists:foreach(fun(Event) ->
        ?assertMatch(#{<<"stream">> := <<"fixture">>, <<"sequence">> := 1,
                       <<"observed_at">> := 1000,
                       <<"process">> := #{<<"pid">> := 42, <<"started">> := 1000}}, Event)
    end, retinue_poe2_service:events()),
    ?assertEqual({ok, Status}, retinue_poe2_service:request(
        #{<<"op">> => <<"get">>, <<"dataset">> => <<"session">>})),
    ?assertMatch({ok, #{<<"unchanged">> := true, <<"revision">> := 1}}, publish(Sample)),
    ?assertEqual(Status, retinue_poe2_service:status()),
    ?assertEqual({error, session_sequence_conflict},
                 publish(with_player(Sample, #{<<"gold">> => 43}))),
    ?assertEqual({error, session_sequence_conflict}, publish(Sample#{<<"observed_at">> => 1001})),
    ?assertEqual({error, stale_session_sample}, publish(sample(0))),
    ?assertEqual(Status, retinue_poe2_service:status()),
    ?assertMatch({ok, #{<<"unchanged">> := true}},
                 publish((sample(0))#{<<"stream">> => <<"restarted">>})),
    ?assertEqual([], at_sequence(0)).

changes(_) ->
    ?assertMatch({ok, _}, publish(sample(1))),
    Sample = changed(2),
    ?assertMatch({ok, #{<<"revision">> := 2}}, publish(Sample)),
    ?assertEqual([<<"state">>, <<"area">>, <<"xp">>, <<"level">>, <<"gold">>,
                  <<"panel">>, <<"death">>], kinds(at_sequence(2))),
    [Death] = [E || #{<<"kind">> := <<"death">>} = E <- at_sequence(2)],
    ?assertMatch(#{<<"from">> := 100, <<"to">> := 0, <<"character">> := <<"ExampleCharacter">>}, Death),
    ?assertMatch({ok, _}, publish(with_player(changed(3), #{<<"name">> => <<"OtherCharacter">>}))),
    ?assertEqual([<<"character">>, <<"xp">>, <<"level">>, <<"gold">>], kinds(at_sequence(3))).

changed(Sequence) ->
    with_snapshot(with_player(sample(Sequence), #{<<"experience">> => 1800, <<"level">> => 3,
                                                   <<"gold">> => 43, <<"life">> => 0}),
                  #{<<"scene">> => <<"escape_menu">>, <<"states">> => [<<"InGameState">>, <<"EscapeState">>],
                    <<"area">> => #{<<"name">> => <<"Clearfell Encampment">>, <<"in_town">> => true,
                                    <<"change_key">> => 8},
                    <<"panels">> => #{<<"inventory">> => true, <<"stash">> => null}}).

heartbeat(Root) ->
    {ok, Ref, _} = retinue_poe2_service:subscribe(self()),
    ?assertMatch({ok, _}, publish(sample(1))),
    received(Ref, 1),
    Before = retinue_poe2_service:status(),
    Path = filename:join(Root, "session.json"),
    {ok, Bytes} = file:read_file(Path),
    ok = file:make_dir(Path ++ ".tmp"),
    ?assertMatch({ok, #{<<"revision">> := 1, <<"unchanged">> := true}}, publish(sample(2))),
    After = retinue_poe2_service:status(),
    ?assertEqual(Before#{<<"sequence">> => 2, <<"observed_at">> => 2000}, After),
    ?assertEqual({ok, Bytes}, file:read_file(Path)),
    no_event(Ref),
    ?assertMatch({ok, #{<<"unchanged">> := true}}, publish(sample(2))),
    no_event(Ref),
    {ok, Ref2, After} = retinue_poe2_service:subscribe(self()),
    ok = retinue_poe2_service:unsubscribe(Ref2).

persistence(Root) ->
    ?assertMatch({ok, _}, publish(sample(1))),
    ?assertMatch({ok, _}, publish(changed(2))),
    Status = retinue_poe2_service:status(),
    {ok, Info} = file:read_file_info(filename:join(Root, "session.json")),
    ?assertEqual(8#600, Info#file_info.mode band 8#777),
    restart(),
    ?assertEqual(Status, retinue_poe2_service:status()),
    ?assertMatch({ok, #{<<"unchanged">> := true}}, publish(changed(2))),
    ?assertMatch({ok, #{<<"unchanged">> := true}}, publish(changed(3))),
    restart(),
    ?assertEqual(Status, retinue_poe2_service:status()).

subscriptions(_) ->
    {ok, Ref, #{<<"revision">> := 0}} = retinue_poe2_service:subscribe(self()),
    ?assertMatch({ok, _}, publish(waiting(1))),
    received(Ref, 1),
    ?assertMatch({ok, _}, publish(failed(2))),
    received(Ref, 2),
    ?assertMatch(#{<<"status">> := <<"error">>, <<"current">> := null}, retinue_poe2_service:status()),
    ?assertMatch({ok, _}, publish(sample(3))),
    received(Ref, 3),
    ok = retinue_poe2_service:unsubscribe(Ref),
    ?assertMatch({ok, _}, publish(changed(4))),
    no_event(Ref).

failed_persistence(Root) ->
    {ok, Ref, _} = retinue_poe2_service:subscribe(self()),
    ?assertMatch({ok, _}, publish(sample(1))),
    received(Ref, 1),
    Before = retinue_poe2_service:status(),
    Temp = filename:join(Root, "session.json.tmp"),
    ok = file:make_dir(Temp),
    ?assertMatch({error, {session_persistence_failed, _}}, publish(changed(2))),
    ?assertEqual(Before, retinue_poe2_service:status()),
    no_event(Ref),
    ok = file:del_dir(Temp),
    ?assertMatch({ok, #{<<"revision">> := 2}}, publish(changed(2))),
    received(Ref, 2).

unknown_is_not_zero(_) ->
    ?assertMatch({ok, _}, publish(sample(1))),
    Partial = with_snapshot(with_player(sample(2), #{<<"gold">> => null, <<"life">> => null}),
        #{<<"area">> => null, <<"panels">> => #{<<"inventory">> => null},
          <<"issues">> => [#{<<"field">> => <<"life">>, <<"reason">> => <<"unreadable component">>}]}),
    ?assertMatch({ok, _}, publish(Partial)),
    ?assertEqual([], at_sequence(2)),
    ?assertEqual(maps:get(<<"snapshot">>, Partial), maps:get(<<"current">>, retinue_poe2_service:status())),
    ?assertMatch({ok, _}, publish(with_player(sample(3), #{<<"life">> => 0}))),
    ?assertEqual([], deaths()),
    ?assertMatch({ok, _}, publish(failed(4))),
    ?assertMatch(#{<<"current">> := null, <<"status">> := <<"error">>}, retinue_poe2_service:status()),
    ?assertEqual([], at_sequence(4)),
    ?assertMatch({ok, _}, publish(waiting(5))),
    ?assertMatch(#{<<"current">> := null, <<"process">> := null, <<"error">> := null},
                 retinue_poe2_service:status()).

death_requires_continuity(_) ->
    Cases = [
        fun(S) -> with_player(S, #{<<"name">> => <<"Other">>}) end,
        fun(S) -> with_player(S, #{<<"class">> => <<"Monk">>}) end |
        [fun(S) -> S#{<<"process">> => (maps:get(<<"process">>, S))#{Key => Value}} end
         || {Key, Value} <- [{<<"pid">>, 43}, {<<"started">>, 1001},
                             {<<"image_base">>, 16#150000000},
                             {<<"executable">>, <<"/other/PathOfExile_x64.exe">>}]]],
    Next = lists:foldl(fun(Change, N) ->
        ?assertMatch({ok, _}, publish(sample(N))),
        ?assertMatch({ok, _}, publish(Change(with_player(sample(N + 1), #{<<"life">> => 0})))),
        ?assertEqual([], deaths()),
        N + 2
    end, 1, Cases),
    lists:foldl(fun(Gap, N) ->
        ?assertMatch({ok, _}, publish(sample(N))),
        ?assertMatch({ok, _}, publish(Gap(N + 1))),
        ?assertMatch({ok, _}, publish(with_player(sample(N + 2), #{<<"life">> => 0}))),
        ?assertEqual([], deaths()),
        N + 3
    end, Next, [fun retinue_poe2_fixture:waiting/1, fun retinue_poe2_fixture:failed/1,
                 fun(N) -> with_snapshot(sample(N), #{<<"player">> => null}) end,
                 fun(N) -> with_player(sample(N), #{<<"life">> => null}) end]),
    ?assertEqual([], deaths()).

history_bound(_) ->
    lists:foreach(fun(N) ->
        ?assertMatch({ok, _}, publish(with_player(sample(N), #{<<"experience">> => 600 + N})))
    end, lists:seq(1, 140)),
    Events = retinue_poe2_service:events(),
    ?assertEqual(128, length(Events)),
    ?assertEqual(lists:seq(13, 140), [maps:get(<<"sequence">>, E) || E <- Events]),
    restart(),
    ?assertEqual(Events, retinue_poe2_service:events()).

cache_validation(Root) ->
    ?assertMatch({ok, _}, publish(sample(1))),
    Good = retinue_poe2_service:status(),
    [Event | _] = maps:get(<<"events">>, Good),
    Invalid = [#{<<"game">> => <<"poe2">>, <<"source">> => <<"/Client.txt">>,
                 <<"revision">> => 3, <<"current">> => #{}, <<"events">> => []},
               Good#{<<"schema">> => 1}, Good#{<<"revision">> => -1},
               Good#{<<"events">> => lists:duplicate(129, Event)},
               Good#{<<"events">> => [Event#{<<"kind">> => <<"untrusted">>}]},
               Good#{<<"current">> => #{}}, maps:remove(<<"observed_at">>, Good)],
    lists:foreach(fun(Cache) ->
        gen_server:stop(retinue_poe2_service),
        ok = file:write_file(filename:join(Root, "session.json"), json:encode(Cache)),
        {ok, _} = retinue_poe2_service:start_link(),
        ?assertEqual(retinue_poe2_session:empty(), retinue_poe2_service:status())
    end, Invalid),
    gen_server:stop(retinue_poe2_service),
    ok = file:write_file(filename:join(Root, "session.json"), binary:copy(<<"x">>, 4 * 1024 * 1024 + 1)),
    {ok, _} = retinue_poe2_service:start_link(),
    ?assertEqual(retinue_poe2_session:empty(), retinue_poe2_service:status()).

hot_update_drops_recoverable_log_state_test() ->
    Ref = make_ref(),
    State = #{snapshot => #{<<"source">> => <<"/Client.txt">>, <<"current">> => #{}},
              path => "/tmp/session.json", subscribers => #{Ref => self()}},
    {ok, Updated} = retinue_poe2_service:code_change(old, State, hot_update),
    ?assertEqual(State#{snapshot => retinue_poe2_session:empty()}, Updated),
    ?assertEqual({ok, Updated}, retinue_poe2_service:code_change(current, Updated, hot_update)).

sample_validation_test_() ->
    Sample = sample(1),
    Cases = [
        {[<<"stream">>], <<>>}, {[<<"stream">>], binary:copy(<<"x">>, 129)},
        {[<<"sequence">>], -1}, {[<<"sequence">>], 16#10000000000000000}, {[<<"sequence">>], 1.0},
        {[<<"observed_at">>], -1}, {[<<"observed_at">>], 16#10000000000000000},
        {[<<"status">>], <<"idle">>}, {[<<"status">>], <<"waiting">>},
        {[<<"status">>], <<"error">>}, {[<<"error">>], <<"unexpected">>},
        {[<<"process">>], null}, {[<<"snapshot">>], null},
        {[<<"process">>, <<"pid">>], -1}, {[<<"process">>, <<"pid">>], 16#100000000},
        {[<<"process">>, <<"started">>], -1}, {[<<"process">>, <<"image_base">>], 16#10000000000000000},
        {[<<"process">>, <<"executable">>], binary:copy(<<"x">>, 4097)},
        {[<<"snapshot">>, <<"scene">>], <<"orbiter">>},
        {[<<"snapshot">>, <<"states">>], lists:duplicate(17, <<"State">>)},
        {[<<"snapshot">>, <<"states">>], [binary:copy(<<"s">>, 65)]},
        {[<<"snapshot">>, <<"states">>], [<<255>>]},
        {[<<"snapshot">>, <<"player">>, <<"name">>], binary:copy(<<"x">>, 257)},
        {[<<"snapshot">>, <<"player">>, <<"class">>], binary:copy(<<"x">>, 129)},
        {[<<"snapshot">>, <<"player">>, <<"level">>], 0}, {[<<"snapshot">>, <<"player">>, <<"level">>], 101},
        {[<<"snapshot">>, <<"player">>, <<"experience">>], -1},
        {[<<"snapshot">>, <<"player">>, <<"experience">>], 16#100000000},
        {[<<"snapshot">>, <<"player">>, <<"experience">>], null},
        {[<<"snapshot">>, <<"player">>, <<"gold">>], -16#80000001},
        {[<<"snapshot">>, <<"player">>, <<"gold">>], 16#80000000},
        {[<<"snapshot">>, <<"player">>, <<"life">>], -1},
        {[<<"snapshot">>, <<"player">>, <<"life">>], 16#80000000},
        {[<<"snapshot">>, <<"area">>, <<"name">>], binary:copy(<<"x">>, 513)},
        {[<<"snapshot">>, <<"area">>, <<"in_town">>], null},
        {[<<"snapshot">>, <<"area">>, <<"change_key">>], 16#100000000},
        {[<<"snapshot">>, <<"panels">>], #{<<"unknown">> => true}},
        {[<<"snapshot">>, <<"panels">>], #{<<"inventory">> => 0}},
        {[<<"snapshot">>, <<"issues">>], lists:duplicate(17, #{<<"field">> => <<"x">>, <<"reason">> => <<"x">>})},
        {[<<"snapshot">>, <<"issues">>], [#{<<"field">> => binary:copy(<<"x">>, 65), <<"reason">> => <<"x">>}]},
        {[<<"snapshot">>, <<"issues">>], [#{<<"field">> => <<"x">>, <<"reason">> => binary:copy(<<"x">>, 2049)}]}],
    [?_assertEqual({error, invalid_session_sample}, retinue_poe2_session:sample(Data)) ||
        Data <- [#{}, [], maps:remove(<<"error">>, Sample), maps:remove(<<"snapshot">>, Sample),
                 (failed(1))#{<<"error">> => null}, (failed(1))#{<<"error">> => binary:copy(<<"x">>, 2049)} |
                 [put(Sample, Path, Value) || {Path, Value} <- Cases]]].

validation_bounds_and_sanitization_test() ->
    S = with_player(sample(1), #{<<"class">> => null, <<"level">> => 100,
                                 <<"experience">> => 16#ffffffff, <<"gold">> => -16#80000000,
                                 <<"life">> => 16#7fffffff}),
    ?assertMatch({ok, _}, retinue_poe2_session:sample(S#{<<"sequence">> => 16#ffffffffffffffff})),
    ?assertMatch({ok, _}, retinue_poe2_session:sample(waiting(1))),
    ?assertMatch({ok, _}, retinue_poe2_session:sample((failed(1))#{<<"process">> => null})),
    lists:foreach(fun(Scene) ->
        ?assertMatch({ok, _}, retinue_poe2_session:sample(with_snapshot(sample(1),
            #{<<"scene">> => Scene, <<"states">> => [], <<"player">> => null,
              <<"area">> => null, <<"panels">> => #{}})))
    end, [<<"unknown">>, <<"login">>, <<"select_character">>, <<"loading">>, <<"in_game">>, <<"escape_menu">>]),
    Clean = with_snapshot(sample(1), #{<<"issues">> => [#{<<"field">> => <<"stash">>, <<"reason">> => <<"unavailable">>}]}),
    Dirty = with_player(with_snapshot(Clean, #{<<"raw">> => <<"private">>,
        <<"issues">> => [#{<<"field">> => <<"stash">>, <<"reason">> => <<"unavailable">>,
                           <<"raw">> => <<"private">>}]}), #{<<"raw">> => <<"private">>}),
    ?assertEqual({ok, Clean}, retinue_poe2_session:sample(Dirty#{
        <<"source">> => <<"/Client.txt">>, <<"raw">> => <<"private">>,
        <<"process">> => (maps:get(<<"process">>, Dirty))#{<<"raw">> => <<"private">>}})).

put(_, [], Value) -> Value;
put(Map, [Key | Rest], Value) -> Map#{Key => put(maps:get(Key, Map), Rest, Value)}.
kinds(Events) -> [maps:get(<<"kind">>, Event) || Event <- Events].
at_sequence(N) -> [E || #{<<"sequence">> := Sequence} = E <- retinue_poe2_service:events(), Sequence =:= N].
deaths() -> [E || #{<<"kind">> := <<"death">>} = E <- retinue_poe2_service:events()].
restart() ->
    gen_server:stop(retinue_poe2_service),
    {ok, _} = retinue_poe2_service:start_link().
received(Ref, Revision) ->
    receive {retinue_poe2_session, Ref, #{<<"revision">> := Revision}} -> ok
    after 1000 -> error(no_session_event) end.
no_event(Ref) ->
    receive {retinue_poe2_session, Ref, _} -> error(unexpected_session_event) after 20 -> ok end.
