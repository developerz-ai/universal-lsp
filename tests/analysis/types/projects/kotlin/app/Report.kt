package shop.app

import shop.data.Cache
import shop.data.Repo
import shop.data.Store
import shop.data.makeRepo

interface Run {
    fun run(id: String): Store
}

class Report(private val repo: Repo, given: Cache) : Run {
    private val made = makeRepo()

    override fun run(id: String): Store {
        // Members of types from other files, declared and inferred.
        repo.find(id)!!.get("k")
        repo.find(id)?.where("a")?.where("b")?.put("k")
        repo.cache.get("k")
        repo.primary.get("k")
        repo.spare().put("k")
        made.store.get("k")
        // A base's property, in the other file.
        repo.shared.put("k")
        Store.open("path").put("k")
        val fallback = repo.find(id) ?: Store("f")
        fallback.put("k")
        val chosen = if (id == "a") repo.cache else Cache()
        chosen.put("k")
        val filled = Cache().apply { put("in") }
        filled.get("k")
        when (val found = repo.find(id)) {
            null -> {}
            else -> found.put("k")
        }
        listOf("a").forEach { key -> repo.store.put(key) }
        (id as? Cache)?.put("k")
        return fallback
    }

    fun unproven(all: List<Cache>, any: Any, vararg more: Store) {
        all.first().put("k")
        repo.pick("a").put("k")
        all.forEach { it.put("k") }
        for (repo in all) {
            repo.put("k")
        }
        with(any) { repo.store.put("k") }
        val (left, right) = all
        left.put("k")
    }
}
