defmodule Shop.Accounts do
  @moduledoc "Looks up and greets accounts."

  alias Shop.Repo
  import Ecto.Query, only: [from: 2]

  defstruct [:id, :name]

  @default_region "eu"

  def region do
    System.get_env("SHOP_REGION") || @default_region
  end

  def get(id) when is_integer(id) do
    Repo.get(__MODULE__, id)
  end

  def greet(account) do
    account
    |> display_name()
    |> String.upcase()
  end

  defp display_name(%{name: name}), do: name

  defmacro traced(do: block) do
    quote do
      unquote(block)
    end
  end
end

defprotocol Shop.Describable do
  def describe(value)
end

defimpl Shop.Describable, for: Shop.Accounts do
  def describe(account), do: Shop.Accounts.greet(account)
end

defmodule Shop.AccountsTest do
  use ExUnit.Case

  describe "greet/1" do
    test "upcases the name" do
      assert Shop.Accounts.greet(%{name: "ada"}) == "ADA"
    end
  end
end
