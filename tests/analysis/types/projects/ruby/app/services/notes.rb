module Notes
  def self.store
    @store ||= Shop::Store.new
  end

  # Whatever includes this module decides what `backend` is.
  def write(key)
    backend.put(key)
  end

  def backend
    Shop::Store.new
  end
end

class Printer
  include Notes

  def backend
    Shop::Cache.new
  end

  def print
    Notes.store.get("k")
    store = Shop::Store.new
    helper = -> { store.put("k") }
    helper.call
  end

  def peek
    # `store` above is that method's own.
    store.get("k")
  end
end
