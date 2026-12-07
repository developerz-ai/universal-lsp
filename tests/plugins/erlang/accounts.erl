-module(accounts).
-behaviour(gen_server).

-include("accounts.hrl").
-include_lib("eunit/include/eunit.hrl").

-export([start_link/0, greet/1, region/0]).
-export([init/1, handle_call/3, handle_cast/2]).

-define(DEFAULT_REGION, "eu").

-record(state, {count = 0 :: non_neg_integer()}).

-type name() :: binary() | string().

-spec greet(name()) -> string().
greet(Name) when is_binary(Name) ->
    greet(binary_to_list(Name));
greet(Name) ->
    string:uppercase(display_name(Name)).

region() ->
    case os:getenv("SHOP_REGION") of
        false -> ?DEFAULT_REGION;
        Region -> Region
    end.

start_link() ->
    gen_server:start_link({local, ?MODULE}, ?MODULE, [], []).

init([]) ->
    {ok, #state{}}.

handle_call(count, _From, State = #state{count = Count}) ->
    {reply, Count, State#state{count = Count + 1}}.

handle_cast(_Msg, State) ->
    {noreply, State}.

display_name(Name) ->
    "hi " ++ Name.

greet_test() ->
    ?assertEqual("HI ADA", greet("ada")).
