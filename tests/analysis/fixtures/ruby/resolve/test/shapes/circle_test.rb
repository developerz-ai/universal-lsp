require "shapes/circle"

class CircleTest < Minitest::Test
  def test_area
    Shapes::Circle.new.area
  end
end
