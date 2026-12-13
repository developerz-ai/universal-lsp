require "json"
require_relative "base"

module Shapes
  # A circle.
  class Circle < Base
    include Comparable

    def initialize(radius)
      @radius = radius
    end

    def area
      scale = 3.14
      scale * @radius * @radius
    end

    def self.unit
      Circle.new(1)
    end
  end
end

describe Shapes::Circle do
  it "has an area" do
    expect(Shapes::Circle.unit.area).to be > 0
  end
end

class CircleTest < Minitest::Test
  def test_area
    assert Shapes::Circle.unit.area
  end
end

class Gauge
  MAX = 10
  Reading = Struct.new(:value) do
    def rounded
      value.round
    end
  end

  def level=(v)
    @level = v
    raise RangeError, "over" if v > MAX
  rescue ArgumentError => e
    warn e
  end
end
