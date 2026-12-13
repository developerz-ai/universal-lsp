defmodule Shop.Repo do
  def get(schema, id), do: {schema, id}
end

defmodule Shop.Item do
  defstruct [:id]
end

defmodule Shop.Pricing do
  def price(item), do: item
end

defmodule Shop.Store do
  def count(item), do: item
end
