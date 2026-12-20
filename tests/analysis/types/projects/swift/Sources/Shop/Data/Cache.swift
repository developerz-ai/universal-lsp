public class Cache {
    public var backing: Store? = nil

    public init() {}

    public func get(_ key: String) -> String { key }

    public func put(_ key: String) {}
}
