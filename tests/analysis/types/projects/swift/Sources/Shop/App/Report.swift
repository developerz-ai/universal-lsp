// One function per case: each edge below names the call it is for.
final class Report {
    private let repo: Repo
    private let made = makeRepo()

    init(repo: Repo, given: Cache) { self.repo = repo }

    // Members of types from other files, declared and inferred.
    func forced(id: String) { repo.find(id: id)!.get("k") }
    func chained(id: String) { repo.find(id: id)?.where("a").where("b").put("k") }
    func field() { repo.cache.get("k") }
    func constant() { repo.primary.get("k") }
    func extended() { repo.spareStore().put("k") }
    func inferred() { made.cache.put("k") }
    func statics() { Store.open(path: "p").put("k") }
    func shared() { Store.shared.get("k") }

    func coalesced(id: String) {
        let fallback = repo.find(id: id) ?? Store(name: "f")
        fallback.put("k")
    }

    func ternary(id: String) {
        let chosen = id == "a" ? repo.cache : Cache()
        chosen.put("k")
    }

    func several() {
        let local = Cache(), other = repo.primary
        local.get("k")
        other.get("k")
    }

    func attempted() { try? repo.primary.put("k") }

    // What stays unproven.
    func element(all: [Cache]) { all.first?.put("k") }
    func overloaded() { repo.pick("a").put("k") }
    func closure(all: [Cache]) { all.forEach { $0.put("k") } }

    func looped(all: [Cache]) {
        for repo in all {
            repo.put("k")
        }
    }

    func bound(any: Any) {
        if let repo = any as? Cache {
            repo.put("k")
        }
    }

    func guarded() {
        guard let backing = repo.cache.backing else { return }
        backing.put("k")
    }

    func pattern(all: [Cache]) {
        let (left, right) = (all[0], repo)
        left.put("k")
    }
}
