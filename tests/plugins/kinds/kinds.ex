# What each construct of Elixir is (docs/plugins/kinds.md). After `defs:`, the
# definitions named on that line; a line without it has none (kinds_test.cpp).
defprotocol Shop.Describable do # defs: interface Shop.Describable
  def describe(value) # defs: function Shop.Describable.describe
end

defmodule Shop.Pricer do # defs: module Shop.Pricer
  @type money :: integer # defs: type Shop.Pricer.money
  @callback price(item :: term) :: money # defs: function Shop.Pricer.price
end

defmodule Shop.Item do # defs: module Shop.Item
  defstruct [:sku, price: 0] # defs: field Shop.Item.sku | field Shop.Item.price

  @behaviour Shop.Pricer
  @limit 8 # defs: constant Shop.Item.limit

  def price(item), do: item.price + @limit # defs: function Shop.Item.price
  defp secret(item), do: item # defs: function Shop.Item.secret

  defmacro traced(do: block), do: block # defs: macro Shop.Item.traced
  defguard is_item(x) when is_map(x) # defs: macro Shop.Item.is_item

  defmodule Missing do # defs: module Shop.Item.Missing
    defexception message: "none", code: 1 # defs: field Shop.Item.Missing.message | field Shop.Item.Missing.code
  end

  defmodule Nested do # defs: module Shop.Item.Nested
    def run, do: :ok # defs: function Shop.Item.Nested.run
  end

  defimpl Shop.Describable do
    def describe(item), do: item.sku # defs: function Shop.Describable.Shop.Item.describe
  end
end

defmodule ShopTest do # defs: module ShopTest
  test "keeps an item" do # defs: function ShopTest.keeps an item
    assert true
  end
end
