public protocol Finder {
    func find(id: String) -> Store?
}

public struct Repo: Finder {
    public let primary: Store
    public var cache = Cache(), spare: Store? = nil

    public init(primary: Store) { self.primary = primary }

    public func find(id: String) -> Store? { id == "a" ? primary : spare }

    public func pick(_ id: String) -> Store { primary }

    public func pick(_ id: Int) -> Cache { cache }
}

public func makeRepo() -> Repo { Repo(primary: Store.shared) }
