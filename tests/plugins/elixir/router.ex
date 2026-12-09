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
