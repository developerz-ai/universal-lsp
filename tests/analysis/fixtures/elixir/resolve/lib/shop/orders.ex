defmodule Shop.Orders do
  alias Shop.Repo
  alias Shop.{Item, Pricing}
  alias Shop.Store, as: Stock

  # A nested module is seen by its short name with no alias.
  defmodule Totals do
    def sum(items), do: items
  end

  @spec get(integer()) :: Item.t()
  def get(id), do: Repo.get(Item, id)

  def price(item), do: Pricing.price(item)

  def stock(item), do: Stock.count(item)

  def total(items), do: Totals.sum(items)

  # Elixir's own String: Shop.Orders.String is never String without an alias.
  def shout(name), do: String.upcase(name)
end
