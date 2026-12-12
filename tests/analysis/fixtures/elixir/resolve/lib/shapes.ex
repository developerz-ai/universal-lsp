defmodule Shapes do
  alias Shapes.Circle

  def unit_area do
    Circle.area(Circle.new(1.0))
  end

  def describe(shape), do: Shapes.Circle.area(shape)

  # Geo.Circle is another module: Circle here is not Shapes.Circle.
  def elsewhere(shape), do: Geo.Circle.area(shape)
end
