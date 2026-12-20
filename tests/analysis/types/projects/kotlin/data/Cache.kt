package shop.data

/** Every method of it is one of `Store`'s too: the names alone decide nothing. */
class Cache {
    fun get(key: String): String = key

    fun put(key: String) {}

    fun where(key: String): Cache = this
}
