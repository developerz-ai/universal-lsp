{-# LANGUAGE OverloadedStrings #-}
module Shop.Accounts
  ( Account (..)
  , greet
  , region
  ) where

import Data.Char (toUpper)
import qualified Data.Map as Map
import Shop.Repo (find)
import System.Environment (lookupEnv)

data Account = Account
  { accountId :: Int
  , accountName :: String
  }

newtype Region = Region String

type Directory = Map.Map Int Account

class Describable a where
  describe :: a -> String

instance Describable Account where
  describe = greet

defaultRegion :: String
defaultRegion = "eu"

greet :: Account -> String
greet account = map toUpper (displayName account)

displayName :: Account -> String
displayName (Account _ name) = "hi " ++ name

region :: IO Region
region = do
  value <- lookupEnv "SHOP_REGION"
  pure (Region (maybe defaultRegion id value))

lookupAccount :: Int -> Directory -> Maybe Account
lookupAccount key directory = find key directory
