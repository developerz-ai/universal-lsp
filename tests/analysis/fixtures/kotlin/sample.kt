package com.example.shapes

import java.util.ArrayList
import kotlin.math.PI

interface Shape {
    fun area(): Double
}

open class Base

class Circle(private val radius: Double) : Base(), Shape {
    override fun area(): Double = PI * radius * radius

    companion object {
        fun many(): List<Shape> {
            val out = ArrayList<Shape>()
            out.add(Circle(1.0))
            return out
        }
    }
}

fun largest(shapes: List<Shape>): Shape? {
    var best: Shape? = null
    for (s in shapes) {
        if (best == null || s.area() > best.area()) {
            best = s
        }
    }
    return best
}

class CircleTest {
    @Test
    fun areaIsPositive() {
        val c = Circle(2.0)
        check(c.area() > 0)
    }
}
