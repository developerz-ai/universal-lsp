port module Shop.Accounts exposing (Account, Msg(..), greet, update, view)

import Html exposing (Html, button, div, text)
import Html.Events exposing (onClick)
import Shop.Repo as Repo


type alias Account =
    { id : Int
    , name : String
    }


type Msg
    = Greet
    | Rename String


port saveAccount : String -> Cmd msg


greet : Account -> String
greet account =
    String.toUpper (displayName account)


displayName : Account -> String
displayName account =
    "hi " ++ account.name


update : Msg -> Account -> Account
update msg account =
    case msg of
        Greet ->
            account

        Rename name ->
            Repo.rename name account


view : Account -> Html Msg
view account =
    div []
        [ text (greet account)
        , button [ onClick Greet ] [ text "Greet" ]
        ]
