# A class whose `new` another file declares, and one that inherits it.
class Pooled < Shop::Pool
end

class Pooling
  def run
    Shop::Pool.new.put("k")
    Shop::Pool.new.take("k")
    Pooled.new.put("k")
    Pooled.new.take("k")
  end
end
