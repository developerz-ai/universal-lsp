public class Store {
    public let name: String
    public static let shared = Store(name: "shared")

    public init(name: String) { self.name = name }

    public func get(_ key: String) -> String { key }

    public func put(_ key: String) {}

    public func where(_ key: String) -> Store { self }

    public static func open(path: String) -> Store { Store(name: path) }
}
