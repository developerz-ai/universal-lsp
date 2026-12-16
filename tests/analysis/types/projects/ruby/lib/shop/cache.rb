module Shop
  class Cache
    def get(key)
      key
    end

    def put(key)
      key
    end

    def where(key)
      key
    end

    # The top-level class, though `Shop::Store` is nearer.
    def spill(key)
      ::Store.new.put(key)
    end
  end
end
