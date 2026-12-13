package shop.shapes

import shop.units.Meter as Unit

annotation class Audited

interface Shape {
    val sides: Int

    fun area(): Double
}

enum class Color(val rgb: Int) {
    RED(1),
    GREEN(2);

    val hex: String = "#$rgb"

    fun next(): Color = RED
}

class Store<T> {
    fun put(item: T) {}
}

class Cached(private val inner: Shape) : Shape by inner

object Orders : Table("orders")

@Audited
@Table(name = "circles")
class Circle(radius: Unit) : Shape, Comparable<Circle> {
    private var label = "circle"
    override val sides: Int
        get() = 0

    constructor(width: Int, height: Int) : this(Unit(width * height)) {
        check(width)
    }

    override fun area(): Double = 1.0

    override fun compareTo(other: Circle): Int = 0

    fun relabel(other: Circle) {
        this.label = "big"
        label = "small"
        other.label = "other"
    }
}

class Canvas {
    fun draw(points: Map<Int, Int>, target: Any) {
        val store = Store<Shape>()
        store.put(Circle(1, 2))
        val (width, height) = pair()
        for ((x, y) in points) {
            paint(x, y)
        }
        points.forEach { (key, value) -> paint(key, value) }
        when (val found = target) {
            is Circle -> found.area()
        }
        try {
            paint(width, height)
        } catch (error: IllegalStateException) {
            error.printStackTrace()
        }
        shapes().map(Shape::area)
        shapes().forEach(::show)
    }

    private fun paint(x: Int, y: Int) {}

    @GetMapping(value = ["/a", "/b"])
    fun both() {}

    @RequestMapping("/c", method = [RequestMethod.GET])
    fun one() {}
}

fun show(shape: Shape) {}
