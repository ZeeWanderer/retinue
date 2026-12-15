-module(retinue_poe2_inspect).
-export([read/1, read/2]).

read(Text) -> read(Text, false).

read(Text, Wait) ->
    case retinue_poe2_trade_item:parse(Text, #{inspect => true}) of
        {ok, Parsed} ->
            Base = base_name(Parsed),
            Item = retinue_poe2_catalog:inspect_local(Parsed#{<<"base">> => Base}, Wait),
            Query = case Item of
                #{<<"rarity">> := <<"Unique">>, <<"name">> := Name} when Name =/= <<>> -> Name;
                _ -> Base
            end,
            Url = <<"https://poe2wiki.net/index.php?search=", (uri_string:quote(Query))/binary>>,
            Rates = [#{<<"text">> => <<Label/binary, ": ", (number(Value))/binary>>}
                     || {Label, Value} <- retinue_poe2_trade_properties:damage_rates(Item)],
            Props = [#{<<"text">> => Text0} || #{<<"text">> := Text0} <- maps:get(<<"properties">>, Item),
                                               not is_note(Text0)],
            %% Keep the copied magic name on the plaque, not the stripped lookup key.
            Details = Item#{<<"base">> => maps:get(<<"base">>, Parsed),
                              <<"properties">> => Rates ++ Props,
                              <<"modifiers">> => [copied_tier(Row) || Row <- maps:get(<<"modifiers">>, Item)]},
            {ok, #{<<"item">> => coverage(Details), <<"wiki_url">> => Url}};
        Error -> Error
    end.

coverage(#{<<"item_class">> := <<"Waystones">>} = Item) ->
    Item#{<<"waystone_catalog">> => maps:get(<<"waystone_catalog">>, Item, <<"unavailable">>)};
coverage(Item) -> Item.

copied_tier(#{<<"tier_info">> := _} = Row) -> Row;
copied_tier(#{<<"decorator">> := #{<<"tier">> := Tier}} = Row) ->
    Row#{<<"tier_info">> => #{<<"current">> => Tier}};
copied_tier(Row) -> Row.

is_note(<<"Note:", _/binary>>) -> true;
is_note(_) -> false.

number(N) when N == trunc(N) -> integer_to_binary(trunc(N));
number(N) -> float_to_binary(N, [short]).

base_name(#{<<"rarity">> := <<"Magic">>, <<"base">> := Name, <<"modifiers">> := Rows}) ->
    Affixes = lists:usort([{Kind, Affix} ||
        #{<<"decorator">> := #{<<"affix">> := Kind, <<"name">> := Affix}} <- Rows]),
    case string:trim(lists:foldl(fun strip_affix/2, Name, Affixes)) of
        <<>> -> Name;
        Base -> Base
    end;
base_name(#{<<"base">> := Name}) -> Name.

strip_affix({<<"Prefix">>, Affix}, Name) ->
    case string:prefix(Name, <<Affix/binary, " ">>) of
        nomatch -> Name;
        Rest -> Rest
    end;
strip_affix({<<"Suffix">>, Affix}, Name) ->
    Size = byte_size(Name) - byte_size(Affix) - 1,
    case Name of
        <<Rest:Size/binary, " ", Affix/binary>> -> Rest;
        _ -> Name
    end.
