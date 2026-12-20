package com.acme

import com.acme.shapes.Circle
import com.acme.shapes.doubled
import kotlinx.coroutines.runBlocking

fun main() {
    val c = Circle(2.0)
    c.area()
    c.doubled()
    assist()
    describe(c)
}

fun describe(shape: com.acme.shapes.Shape): Double = shape.area()
