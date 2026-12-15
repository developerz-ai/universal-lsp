// Everyday Kotlin: every form a definition, an import or a use takes.
@file:JvmName("ShopKt")

package com.example.shop

import com.example.store.Repo
import com.example.store.Record as Row
import com.example.kinds.*
import kotlin.math.abs

const val LIMIT = 8
val defaultName: String = "shape"
var counter = 0
    private set
lateinit var shared: Repo
val lazyValue by lazy { compute() }
typealias Id = Long
typealias Mapper<T> = (T) -> T

interface Shape {
    val name: String
    val sides: Int get() = 4
    fun area(): Double
    fun describe(): String = "shape ${area()}"
}

sealed class Event {
    object Started : Event()
    data class Moved(val x: Int, val y: Int) : Event()
    class Named(val name: String) : Event()
}

sealed interface Result<out T>

enum class Color(val code: String) {
    RED("r"),
    GREEN("g") {
        override fun label() = "green"
    };

    open fun label(): String = code

    companion object {
        fun parse(code: String): Color = entries.first { it.code == code }
    }
}

annotation class Audited(val value: String = "")

@JvmInline
value class Meters(val value: Double)

abstract class Base<T : Shape>(protected val repo: Repo, size: Int) {
    private val cache = mutableMapOf<Id, T>()
    var label: String = ""
        get() = field.uppercase()
        set(value) {
            field = value.trim()
        }
    val size = size * 2

    init {
        counter++
    }

    constructor(repo: Repo) : this(repo, 1)

    protected abstract fun make(size: Double): T

    inline fun <reified R> with(mapper: (T) -> R): R = mapper(make(1.0))

    inner class Cursor {
        fun next(): T? = cache[0]
    }

    companion object Factory {
        const val VERSION = "1"

        @JvmStatic
        fun create(): Int = LIMIT
    }
}

class Square(override val name: String, private val side: Double) : Shape, Comparable<Square> {
    override fun area() = side * side

    override fun compareTo(other: Square): Int = side.compareTo(other.side)

    operator fun plus(other: Square) = Square(name, side + other.side)

    infix fun fits(other: Square): Boolean = side <= other.side
}

object Registry : Iterable<Shape> {
    private val shapes = mutableListOf<Shape>()

    fun add(shape: Shape) = shapes.add(shape)

    override fun iterator() = shapes.iterator()
}

fun Shape.doubled(): Double = area() * 2

val Shape.label: String
    get() = "$name:$sides"

fun <T : Comparable<T>> List<T>.largest(): T? = maxOrNull()

suspend fun load(repo: Repo, id: Id): Row? {
    val (first, second) = repo.pair(id)
    return repo.find(id) ?: first as? Row
}

tailrec fun countdown(n: Int): Int = if (n <= 0) 0 else countdown(n - 1)

@Audited("total")
fun total(shapes: List<Shape>, vararg extra: Shape, scale: Double = 1.0): Double {
    fun scaled(shape: Shape) = shape.area() * scale

    val double = { v: Double -> v * 2 }
    val hook = object : Runnable {
        override fun run() {
            counter++
        }
    }
    var sum = 0.0
    for ((index, shape) in shapes.withIndex()) {
        sum += double(scaled(shape)) + index
    }
    extra.forEach { sum += abs(it.doubled()) }
    val kind = when (val head = shapes.firstOrNull()) {
        is Square -> "square"
        null -> "none"
        else -> head.label
    }
    try {
        hook.run()
    } catch (error: IllegalStateException) {
        println(kind)
    }
    return shapes.sumOf(Shape::area) + sum
}

fun compute(): Int = Base.create()

fun main(args: Array<String>) {
    println(total(listOf(Square("a", 1.0))))
}

var field = 0

fun reset() {
    field = 1
}
