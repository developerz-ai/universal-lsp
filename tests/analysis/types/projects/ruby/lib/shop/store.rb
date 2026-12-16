module Shop
  class Store
    def self.open(path)
      store = new
      store.put(path)
      store
    end

    def get(key)
      key
    end

    def put(key)
      key
    end

    def where(key)
      @key = key
      self
    end
  end
end
