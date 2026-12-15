-module(poe2_experience).
-export([valid/2, remaining/2]).

valid(Level, XP) when is_integer(Level), Level >= 1, Level =< 100, is_integer(XP) ->
    case thresholds() of
        unavailable -> false;
        T when Level =:= 100 -> XP =:= element(Level, T);
        T -> XP >= element(Level, T) andalso XP < element(Level + 1, T)
    end;
valid(_, _) -> false.

remaining(Level, XP) ->
    case Level < 100 andalso valid(Level, XP) of
        true -> element(Level + 1, thresholds()) - XP;
        false -> undefined
    end.

%% The native reader embeds this same table. Check persisted observations too:
%% a uint32 from an older reader need not be XP at all.
thresholds() ->
    Key = {?MODULE, thresholds, 1},
    case persistent_term:get(Key, undefined) of
        undefined ->
            try
                Path = filename:join(code:priv_dir(poe2core), "experience.json"),
                {ok, Data} = file:read_file(Path),
                [0 | _] = Levels = json:decode(Data),
                100 = length(Levels),
                true = lists:all(fun is_integer/1, Levels),
                Levels = lists:usort(Levels),
                T = list_to_tuple(Levels),
                persistent_term:put(Key, T),
                T
            catch error:_ -> unavailable end;
        T -> T
    end.
