// What each construct of Kotlin is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
package shop

typealias Id = String // defs: type Id

const val LIMIT = 8 // defs: constant LIMIT
val names = listOf("a") // defs: constant names
val size: Int // defs: variable size
    get() = names.size
var count = 0 // defs: variable count

annotation class Audited // defs: class Audited

enum class Color(val hex: String) { // defs: enum Color | field Color.hex
    RED("f00"), // defs: enum_member Color.RED
    GREEN("0f0"); // defs: enum_member Color.GREEN

    fun next(): Color = GREEN // defs: method Color.next
}

interface Shape { // defs: interface Shape
    val sides: Int // defs: field Shape.sides
    fun area(): Double // defs: method Shape.area
}

data class Point(val x: Double) // defs: class Point | field Point.x

sealed class Base(protected val id: Id) : Shape { // defs: class Base | field Base.id
    var label = "" // defs: field Base.label

    constructor() : this("") // defs: method Base.constructor

    companion object {
        const val MAX = 16 // defs: constant Base.MAX
        fun create(): Base? = null // defs: method Base.create
    }

    class Cursor // defs: class Base.Cursor
}

object Registry { // defs: class Registry
    const val VERSION = "1" // defs: constant Registry.VERSION
    val shapes = mutableListOf<Shape>() // defs: constant Registry.shapes
    fun add(shape: Shape) { // defs: method Registry.add
        val local = shape
        shapes.add(local)
    }
}

fun total(shapes: List<Shape>): Double = shapes.sumOf { it.area() } // defs: function total
fun Shape.twice(): Double = area() * 2 // defs: function Shape.twice
