package shop.data

class Store(private val name: String) {
    fun get(key: String): String = key

    fun put(key: String) {}

    fun where(key: String): Store = this

    companion object {
        fun open(path: String): Store = Store(path)
    }
}
