defmodule Shop.Pricer do
  @type money :: integer
  @callback price(item :: term) :: money
  @callback label(value) :: String.t() when value: term
end

defmodule Shop.Item do
  defstruct [:sku, :price]
end

defmodule Shop.Catalog do
  @behaviour Shop.Pricer

  @typep index :: %{String.t() => Shop.Item}

  plug Shop.Auth, only: [:list]

  defdelegate lookup(sku), to: Shop.Store, as: :get

  def price(%Shop.Item{price: price}), do: price

  def label(value), do: value

  def list(items) do
    items
    |> Enum.map(&label/1)
    |> Enum.map(&Shop.Store.get/1)
    |> Enum.filter(&(&1.price / 2 > 0))
  end

  def child_spec, do: Supervisor.child_spec(Shop.Store, id: :store)
end

defmodule Shop.Store do
  def get(sku), do: %Shop.Item{sku: sku}
end

defmodule Shop.Auth do
  def init(opts), do: opts
end
