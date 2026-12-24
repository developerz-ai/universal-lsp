# What each construct of Ruby is (docs/plugins/kinds.md). After `defs:`, the
# definitions named on that line; a line without it has none (kinds_test.cpp).
LIMIT = 8 # defs: constant LIMIT
$verbose = false # defs: variable $verbose

module Shop # defs: module Shop
  VERSION = "1.0" # defs: constant Shop::VERSION

  Point = Struct.new(:x, :y) # defs: class Shop::Point

  module Area # defs: module Shop::Area
    def area # defs: method Shop::Area::area
      0
    end
  end

  class Shape # defs: class Shop::Shape
    include Area

    DEFAULT = 1 # defs: constant Shop::Shape::DEFAULT
    @@registry = {} # defs: field Shop::Shape::@@registry

    attr_reader :side # defs: method Shop::Shape::side

    def initialize(side) # defs: method Shop::Shape::initialize
      @side = side # defs: field Shop::Shape::@side
    end

    def self.build # defs: method Shop::Shape::build
      new(1)
    end

    class << self
      def reset! # defs: method Shop::Shape::reset!
        local = 1
        local
      end
    end
  end
end

def top_level # defs: method top_level
  Shop::Shape.build
end
