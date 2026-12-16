# Not `Shop::Store`: a name inside `module Shop` never means this one.
class Store
  def get(key)
    key
  end

  def put(key)
    key
  end
end
