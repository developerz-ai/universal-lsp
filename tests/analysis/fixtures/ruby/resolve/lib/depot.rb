require_relative "traits"

class Depot
  include Traits::Priced if ENV["PRICED"]
  extend Traits::Counted
  prepend Traits::Loud

  def self.open; tally; end

  def ring; shout; end

  def method_missing(name) = 4

  def kit
    Class.new { include Traits::Sized }
  end
end
