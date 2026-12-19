package shop.data

open class RepoBase {
    val shared: Store = Store("shared")
}

class Repo(val store: Store, clock: Cache) : RepoBase() {
    val cache = Cache()
    var primary: Store = Store.open("p")
    private val lazily by lazy { Store("l") }

    fun find(id: String): Store? {
        cache.put(id)
        this.primary.put(id)
        if (id.isEmpty()) {
            val cache = Store("inner")
            cache.put(id)
        }
        cache.get(id)
        return store
    }

    // No declared result: its one expression says it.
    fun spare() = Cache()

    // Overloads: which one a call picks is not read.
    fun pick(id: Int): Store = store

    fun pick(id: String): Cache = cache
}

fun makeRepo(): Repo = Repo(Store("s"), Cache())
