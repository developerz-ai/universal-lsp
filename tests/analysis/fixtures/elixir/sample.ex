defmodule Example.Shapes.Circle do
  @moduledoc "A circle."

  alias Example.Shapes.Shape

  defstruct [:radius]

  @behaviour Shape

  @impl true
  def area(%__MODULE__{radius: r}), do: :math.pi() * r * r

  def many do
    Enum.map([1.0, 2.0], fn r -> new(r) end)
  end

  def new(radius) when radius > 0, do: %__MODULE__{radius: radius}

  defp scale(value), do: value * 2
end

defmodule Example.Shapes.CircleTest do
  use ExUnit.Case

  describe "area/1" do
    test "is positive" do
      c = Example.Shapes.Circle.new(2.0)
      assert Example.Shapes.Circle.area(c) > 0
    end
  end
end
