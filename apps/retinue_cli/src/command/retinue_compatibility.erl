-module(retinue_compatibility).

-export([inspect/1, decode/2]).

inspect(Game) ->
    Args = ["compatibility", atom_to_list(Game) | hint(Game)],
    case retinue_native_program:run('retinue-inspect', Args) of
        {ok, Bytes} -> decode(Game, Bytes);
        {error, {companion_binary_not_found, _}} -> {error, <<"retinue-inspect not installed">>};
        {error, {exit_status, _, Output}} when byte_size(Output) > 0 ->
            case unicode:characters_to_binary(Output) of
                Text when is_binary(Text) -> {error, string:trim(Text)};
                _ -> {error, <<"executable inspection failed">>}
            end;
        {error, command_timeout} -> {error, <<"executable inspection timed out">>};
        {error, _} -> {error, <<"retinue-inspect unavailable">>}
    end.

hint(warframe) ->
    case wf_installation:previous_executable() of
        {ok, Path} -> ["--hint", Path];
        none -> []
    end;
hint(poe2) -> [].

decode(Game, Bytes) ->
    Id = atom_to_binary(Game),
    try
        {ok, Data} = retinue_json:decode(Bytes),
        #{<<"schema">> := 1, <<"game">> := Id, <<"status">> := Status} = Data,
        case Status of
            <<"not_found">> ->
                #{<<"reason">> := Reason} = Data,
                true = is_binary(Reason),
                {error, Reason};
            <<"inspected">> ->
                #{<<"sha256">> := Hash, <<"executable">> := Path, <<"source">> := Source,
                  <<"cached">> := Cached, <<"checks">> := [_|_] = Checks} = Data,
                true = is_binary(Path) andalso Path =/= <<>> andalso is_boolean(Cached),
                true = lists:member(Source, [<<"remembered">>, <<"metadata">>, <<"steam">>]),
                true = byte_size(binary:decode_hex(Hash)) =:= 32,
                true = lists:all(fun valid_check/1, Checks),
                Ids = [Key || #{<<"id">> := Key} <- Checks],
                true = length(Ids) =:= length(lists:usort(Ids)),
                {ok, Data}
        end
    catch
        error:_ -> {error, <<"invalid compatibility report from retinue-inspect">>}
    end.

valid_check(#{<<"id">> := Id, <<"label">> := Label, <<"state">> := State, <<"detail">> := Detail}) ->
    is_binary(Id) andalso Id =/= <<>> andalso is_binary(Label) andalso is_binary(Detail)
        andalso lists:member(State, [<<"verified">>, <<"unknown">>, <<"failed">>, <<"blocked">>]);
valid_check(_) -> false.
