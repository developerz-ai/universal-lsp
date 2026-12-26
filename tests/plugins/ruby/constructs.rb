# frozen_string_literal: true

# Everyday Ruby: every form a definition, a require or a use takes.
require "json"
require_relative "store/repo"
require_relative "./kinds"
load "tasks/shop.rake"
autoload :Lazy, "shop/lazy"

LIMIT = 8
$verbose = false

module Shop
  VERSION = "1.0"
  Point = Struct.new(:x, :y) do
    def distance
      Math.sqrt(x**2 + y**2)
    end
  end
  Money = Data.define(:cents, :currency)

  class Error < StandardError; end
  class NotFound < Error
    def initialize(id)
      super("no shape #{id}")
    end
  end

  module Area
    def self.included(base)
      base.extend(ClassMethods)
    end

    module ClassMethods
      def sides(count = nil)
        @sides = count if count
        @sides
      end
    end

    def area
      raise NotImplementedError
    end
  end

  class Shape
    include Area
    include Comparable
    extend Forwardable
    prepend Logging

    attr_reader :side
    attr_writer :label
    attr_accessor :name, :tags

    def_delegators :@tags, :each, :size
    alias_method :length, :size
    alias count size

    @@registry = {}
    @instances = 0
    DEFAULT = new(1)

    class << self
      attr_accessor :instances

      def build(*args, **options, &block)
        new(*args).tap(&block)
      end

      private

      def reset!
        @instances = 0
      end
    end

    def self.parse(text)
      new(Float(text))
    end

    def initialize(side, name: "shape")
      @side = side
      @name = name
      @tags = []
    end

    def area = side**2

    def <=>(other)
      area <=> other.area
    end

    def [](index)
      @tags[index]
    end

    def scale!(factor)
      @side *= factor
      self
    end

    def square?
      true
    end

    protected

    def secret
      @@registry[name]
    end

    private

    def helper(value)
      double = ->(v) { v * 2 }
      triple = lambda { |v| v * 3 }
      adder = proc { |a, b| a + b }
      [double, triple].sum { |fn| fn.call(value) } + adder.call(1, 2)
    end

    private def inline_private; end
    public :helper
    define_method(:dynamic) { |arg| arg }
  end

  class Square < Shape
    sides 4

    def area
      super * 1
    end
  end

  class Store::Nested::Deep < ::Shop::Shape; end

  def self.total(shapes)
    shapes.each_with_index.map do |shape, index|
      shape.area * index
    rescue NotFound => error
      warn error.message
      0
    ensure
      $verbose = true
    end.sum
  end

  module_function

  def helper_fn(text)
    JSON.parse(text, symbolize_names: true)
  end
end

def top_level(first, second = 2, *rest, key:, opt: nil, **others, &block)
  yield first if block_given?
  Shop::Shape.new(first).then { _1.area }
end

Shop::Square.class_eval do
  def patched; end
end

class A::B::C::D; end
module A::B::C::E; end
class ::Rooted::Thing; end

module Outer
  class ::Rooted::Inner; end
  module ::Rooted::Deep::Kit; end
  class ::Rooted::One::Two::Three::Four; end
  class ::Alone; end
end

# A test by its name and its class, and what only its name calls one.
class AreaTest < Minitest::Test
  def test_sides
  end

  def test_with(sides)
  end
end

class Probe
  def test_sides? = true

  class << self
    def test_order = :random
  end
end

module Checks
  def test_shared
  end
end

# Rails associations name model constants.
class Widget
  belongs_to :bar
  belongs_to :other, class_name: 'Foo::Bar'
end
