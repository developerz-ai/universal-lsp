defmodule ShopWeb.Router do
  use Phoenix.Router

  scope "/api", ShopWeb do
    get "/users/:id", UserController, :show
    post "/users", UserController, :create
    resources "/orders", OrderController
  end
end

defmodule Shop.User do
  use Ecto.Schema

  schema "users" do
    field :name, :string
  end
end

defmodule ShopWeb.UserController do
  use Phoenix.Controller

  def show(conn, %{"id" => id}) do
    user = load(id)
    json(conn, describe(user))
  end

  defp load(id), do: Shop.Repo.get(Shop.User, id)

  defp describe(user), do: user.name
end

defimpl String.Chars, for: Shop.User do
  def to_string(user), do: user.name
end

defimpl String.Chars, for: Shop.Order do
  def to_string(order), do: order.id
end

defmodule Shop.Report do
  def node_name, do: :erlang.node

  def run, do: describe("invoice")

  defp describe(kind), do: kind
end

defmodule Helpers do
  defimpl String.Chars, for: URI do
    def to_string(uri), do: uri.host
  end

  defimpl Inspect, for: [Shop.User, Shop.Order] do
    def inspect(value, _opts), do: value
  end

  defimpl Enumerable do
    def count(_helpers), do: {:ok, 0}
  end

  defmodule Nested do
    defimpl Enumerable do
      def count(_nested), do: {:ok, 1}
    end
  end

  def label(kind_end), do: describe kind_end

  def quoted, do: describe("a do: b")

  def empty, do: setup()

  defp setup, do: :ok

  defp describe(kind), do: kind
end

defmodule Shop.ReportTest do
  use ExUnit.Case

  test "runs", do: :ok

  test "with context", ctx, do: ctx

  test "with a map", %{user: user}, do: user

  test "on the next line",
    do:
      :ok
end
