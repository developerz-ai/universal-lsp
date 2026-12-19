module Shop
  # Its instances are made elsewhere: `Pool.new` gives a Cache.
  class Pool
    def self.new
      Cache.new
    end

    def take(key)
      key
    end
  end
end
