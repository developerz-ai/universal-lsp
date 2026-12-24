-- What each construct of Haskell is (docs/plugins/kinds.md). After `defs:`, the
-- definitions named on that line; a line without it has none (kinds_test.cpp).
module Shop where -- defs: module Shop

data Color -- defs: enum Color
  = Red -- defs: enum_member Color.Red
  | Green Int -- defs: enum_member Color.Green
  | Blue { shade :: Int } -- defs: enum_member Color.Blue | field Color.Blue.shade

data Point = Point -- defs: struct Point
  { px :: Int -- defs: field Point.px
  , py :: Int -- defs: field Point.py
  }

data Wrapped = Wrapped Int -- defs: type Wrapped

data Void -- defs: type Void

newtype Name = Name { unName :: String } -- defs: type Name | field Name.unName

type Alias = String -- defs: type Alias

class Shape a where -- defs: interface Shape
  area :: a -> Double -- defs: method Shape.area

limit :: Int
limit = 8 -- defs: constant limit

double :: Int -> Int
double x = x + x -- defs: function double
