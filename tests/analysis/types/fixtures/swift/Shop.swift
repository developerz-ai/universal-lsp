class Store {
    let name: String
    static let shared = Store(name: "s")

    init(name: String) { self.name = name }

    func get(_ key: String) -> String { key }

    func where(_ key: String) -> Store { self }

    static func open(path: String) -> Store { Store(name: path) }
}

struct Repo {
    let primary: Store
    var held = Store(name: "h"), spare: Store? = nil
    var limit: Int = 10

    func find(id: String) -> Store? { id == "a" ? primary : held }

    func copy() -> Repo { Repo(primary: primary) }
}

extension Store {
    func twice() -> Store {
        let me = self
        return me.where("a")
    }
}

func run(repo: Repo, all: [Store], any: Any) {
    guard let found = repo.find(id: "a") else { return }
    let again = repo.held.where("a").where("b")
    let sure = repo.find(id: "b")!
    let maybe = repo.find(id: "c")?.where("d")
    let opened = Store.open(path: "p")
    let fallback = repo.spare ?? Store.shared
    let cast = any as? Store
    for each in all {
        each.get("k")
    }
    let first = all[0]
    let made = { (s: Store) -> Store in s.twice() }
    let count = repo.limit
}
