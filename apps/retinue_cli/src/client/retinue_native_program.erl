%%%-------------------------------------------------------------------
%% Native companion discovery and Warframe transient systemd lifecycle.
%%%-------------------------------------------------------------------
-module(retinue_native_program).

-export([binary/1, run/2, run_command/3, run_command_raw/3]).

-ifdef(TEST).
-export([binary_candidates/3]).
-endif.

-define(COMMAND_TIMEOUT, 120000).

-type program() :: wfcompanion | poe2companion | arccompanion | 'retinue-inspect'.


-doc "Find a native program in the current installation or shell path.".
-spec binary(program()) -> {ok, file:filename_all()} | {error, term()}.
binary(App) ->
    Script = resolve_script_path(filename:absname(escript_name()), 8),
    Variable = case App of
        wfcompanion -> "WFCOMPANION_BIN";
        poe2companion -> "POE2COMPANION_BIN";
        arccompanion -> "ARCCOMPANION_BIN";
        'retinue-inspect' -> "RETINUE_INSPECT_BIN"
    end,
    Candidates = binary_candidates(App, Script, os:getenv(Variable)),
    case [Path || Path <- Candidates, filelib:is_regular(Path)] of
        [Path | _] -> {ok, Path};
        [] -> {error, {companion_binary_not_found, Candidates}}
    end.


-doc "Run a native command and collect output.".
-spec run(program(), [string()]) -> {ok, binary()} | {error, term()}.
run(App, Args) ->
    case binary(App) of
        {ok, Path} when App =:= 'retinue-inspect' ->
            run_command(Path, Args, [], 65536);
        {ok, Path} -> run_command(Path, Args, []);
        {error, _Reason} = Error -> Error
    end.


binary_candidates(App, Script, Environment) ->
    Name = atom_to_list(App),
    ScriptDir = filename:dirname(Script),
    Env = case Environment of false -> []; "" -> []; Value -> [filename:absname(Value)] end,
    unique(Env ++ [
        filename:absname(filename:join(ScriptDir, Name)),
        filename:join([retinue_build:install_root(), "bin", Name]),
        filename:join([retinue_build:update_root(), "bin", Name])
    ] ++ path_candidate(Name)).

escript_name() ->
    try escript:script_name() of
        undefined -> filename:absname("retinue");
        Name -> Name
    catch
        _:_ -> filename:absname("retinue")
    end.

resolve_script_path(Path, 0) -> Path;
resolve_script_path(Path, Remaining) ->
    case file:read_link(Path) of
        {ok, Target} ->
            Next = case filename:pathtype(Target) of
                absolute -> Target;
                _ -> filename:join(filename:dirname(Path), Target)
            end,
            resolve_script_path(filename:absname(Next), Remaining - 1);
        {error, _Reason} -> Path
    end.

path_candidate(Name) ->
    case os:find_executable(Name) of
        false -> [];
        Path -> [Path]
    end.

unique(Paths) ->
    lists:reverse(
      element(1,
              lists:foldl(
                fun(Path, {Acc, Seen}) ->
                    case sets:is_element(Path, Seen) of
                        true -> {Acc, Seen};
                        false -> {[Path | Acc], sets:add_element(Path, Seen)}
                    end
                end,
                {[], sets:new()},
                Paths))).

run_command(Executable, Args, Environment) ->
    run_command(Executable, Args, Environment, infinity).

run_command(Executable, Args, Environment, Limit) ->
    case run_command_raw(Executable, Args, Environment, Limit) of
        {0, Output} -> {ok, Output};
        {error, _Reason} = Error -> Error;
        {Status, Output} -> {error, {exit_status, Status, Output}}
    end.

run_command_raw(Executable, Args, Environment) ->
    run_command_raw(Executable, Args, Environment, infinity).

run_command_raw(Executable, Args, Environment, Limit) ->
    try
        Port = open_port(
                 {spawn_executable, Executable},
                 [binary, exit_status, stderr_to_stdout, {args, Args}, {env, Environment}]),
        collect_port(Port, [], Limit)
    catch
        Class:Reason -> {error, {command_start_failed, Executable, Class, Reason}}
    end.

collect_port(Port, Acc, Remaining) ->
    receive
        {Port, {data, Data}} when Remaining =:= infinity ->
            collect_port(Port, [Data | Acc], infinity);
        {Port, {data, Data}} when byte_size(Data) =< Remaining ->
            collect_port(Port, [Data | Acc], Remaining - byte_size(Data));
        {Port, {data, _}} ->
            erlang:port_close(Port),
            {error, output_limit};
        {Port, {exit_status, Status}} ->
            {Status, iolist_to_binary(lists:reverse(Acc))}
    after ?COMMAND_TIMEOUT ->
        erlang:port_close(Port),
        {error, command_timeout}
    end.
