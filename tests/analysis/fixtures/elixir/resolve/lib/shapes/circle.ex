defmodule Shapes.Circle do
  defstruct [:radius]

  def new(radius), do: %__MODULE__{radius: radius}

  def area(circle), do: scale(circle.radius) * circle.radius

  defp scale(value), do: value
end
