package shop

class Store(val name: String) {
    fun get(key: String): String = key

    fun where(key: String): Store = this

    companion object {
        fun open(path: String): Store = Store(path)
    }
}

class Repo(val primary: Store, spare: Store) {
    val held = Store("h")
    var limit: Int = 10

    fun find(id: String): Store? = if (id == "a") primary else held

    fun copy() = Repo(primary, held)
}

fun Store.twice(): Store {
    val self = this
    return self.where("a")
}

fun run(repo: Repo, all: List<Store>, any: Any) {
    val found = repo.find("a") ?: return
    val again = found.where("a").where("b")
    val sure = repo.find("b")!!
    val opened = Store.open("p")
    val filled = Store("f").apply { get("k") }
    val picked = when (any) {
        is String -> sure
        else -> again
    }
    val mixed = if (any == 1) repo else picked
    for (each: Store in all) {
        each.get("k")
    }
    all.forEach { it.get("k") }
    all.forEach { item: Store -> item.get("k") }
    val count = repo.limit
}
