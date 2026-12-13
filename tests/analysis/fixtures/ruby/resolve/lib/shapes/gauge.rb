module Shapes
  UNIT = "cm"
  Reading = Struct.new(:value) do
    def rounded; value.round; end
  end

  # A setter is not its getter, and a constant is not the method of its name.
  class Gauge
    MAX = 10

    def level; @level; end

    def level=(v)
      @level = v
    end

    def MAX; level; end

    def full?; level == MAX; end

    def read; Reading.new(level).rounded; end
  end
end
