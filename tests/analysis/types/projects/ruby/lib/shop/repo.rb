module Shop
  class Repo
    attr_reader :store
    attr_accessor :fallback

    def initialize(clock)
      @store = Store.new
      @fallback = Store.new
      @clock = clock
      @cache = nil
    end

    def self.build
      new(Time.now)
    end

    def cache
      @cache ||= Cache.new
    end

    def find(key)
      return store if key.nil?

      if key.empty?
        raise ArgumentError, "no key"
      else
        @store
      end
    end

    # Two types: neither is proven.
    def either(key)
      key ? store : cache
    end

    def clock
      @clock
    end
  end
end
