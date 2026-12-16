# Ruby's inferred types, with the reason for each: no declared type anywhere.
module Shop
  Price = Struct.new(:amount)

  class Store
    def get(key) = key

    def where(_key)
      self
    end
  end

  class Repo
    attr_reader :store

    def self.build
      new
    end

    def initialize
      @store = Store.new
      @hits = 0
    end

    def cache
      @cache ||= Store.new
    end

    def find(key)
      raise ArgumentError unless key
      return store if key == 1

      if key == 2
        cache
      else
        @store.where(key)
      end
    end
  end

  class App
    LIMIT = 10

    def run(list, fallback = Store.new)
      repo = Repo.build
      found = repo.find(1)
      again = found.where(2).where(3)
      price = Price.new(LIMIT)
      picked = list.empty? ? nil : again
      picked.get("k")
      mixed = found
      mixed = list.first if list.any?
      [price, mixed, fallback]
    end
  end
end
