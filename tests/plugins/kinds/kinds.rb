# What each construct of Ruby is (docs/plugins/kinds.md). After `defs:`, the
# definitions named on that line; a line without it has none (kinds_test.cpp).
LIMIT = 8 # defs: constant LIMIT
$verbose = false # defs: variable $verbose

module Shop # defs: module Shop
  VERSION = "1.0" # defs: constant Shop::VERSION

  Point = Struct.new(:x, :y) # defs: class Shop::Point | method Shop::Point::x | method Shop::Point::y
  Money = Data.define(:cents) # defs: class Shop::Money | method Shop::Money::cents
  class Row < Struct.new(:id); end # defs: class Shop::Row | method Shop::Row::id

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

class Till # defs: class Till
  scope :open, -> { where(closed_at: nil) } # defs: method Till::open
end

RSpec.describe Till do
  let(:till) { Till.new } # defs: method till
  let!(:other) { Till.new } # defs: method other
  subject(:drawer) { till } # defs: method subject | method drawer

  def pay # defs: method pay
    till
  end
end

RSpec.shared_examples "a closable thing" do # defs: section a closable thing
  class Fake # defs: class Fake
  end
end

FactoryBot.define do
  factory :till do # defs: section till
    factory :open_till, traits: [:open] # defs: section open_till
  end
end
Fabricator(:shelf) # defs: section shelf

scope :admin, module: "admin" do
end

namespace :db do
  task :sweep, [:days] => :environment do # defs: section sweep
  end

  task tidy: :environment do # defs: section tidy
  end
end
