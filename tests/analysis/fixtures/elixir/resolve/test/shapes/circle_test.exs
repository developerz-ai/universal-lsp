defmodule Shapes.CircleTest do
  use ExUnit.Case

  describe "area/1" do
    test "is the radius squared" do
      assert Shapes.Circle.area(Shapes.Circle.new(2.0)) == 4.0
    end
  end
end
