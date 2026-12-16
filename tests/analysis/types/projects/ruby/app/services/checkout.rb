class Checkout < Shop::Base
  DEFAULT = Shop::Cache.new

  def initialize(order)
    @order = order
    @repo = Shop::Repo.build
  end

  def call
    # A class method from another file returns an instance of that class.
    @repo.find("a").get("k")
    # A memoized reader, and an `attr_reader`, of a type from another file.
    @repo.cache.put("k")
    repo.store.put("k")
    # `self` stays the type it was called on.
    repo.store.where("a").where("b").get("k")
    Shop::Store.open("path").where("c")
    # Inherited from another file's class.
    audit.put("k")
    DEFAULT.put("k")
    fresh = Shop::Repo.new(nil).tap { |r| r.clock }
    fresh.find("b").put("k")
  end

  def unproven(list)
    # A parameter, a field anyone may write, a method with two types and a
    # block's argument are not known.
    @order.get("k")
    @repo.fallback.get("k")
    @repo.either("a").get("k")
    list.each { |each| each.put("k") }
  end

  private

  def repo
    @repo
  end
end
