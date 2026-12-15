-module(wf_installation).

-export([previous_executable/0]).

%% Before companions recorded locations, equipment captures included the mapped
%% image. Only reuse its path; the catalog's hash is not evidence about the file now.
previous_executable() ->
    Path = wf_paths:cache_file("game-metadata.term"),
    try
        true = filelib:is_regular(Path) andalso filelib:file_size(Path) =< 4194304,
        {ok, Bytes} = file:read_file(Path),
        case Bytes of
            <<131, 80, Size:32, _/binary>> when Size > 16777216 -> none;
            _ -> executable(binary_to_term(Bytes, [safe]))
        end
    catch
        error:_ -> none
    end.

executable(#{version := 2, snapshot := #{data := Data, revision := _, updated_at := _}}) ->
    case maps:get(<<"capture_error">>, Data, Data) of
        #{<<"executable">> := #{<<"path">> := <<"/", _/binary>> = Path}} when byte_size(Path) =< 4096 ->
            case unicode:characters_to_list(Path) of
                List when is_list(List) -> {ok, List};
                _ -> none
            end;
        _ -> none
    end;
executable(_) -> none.
