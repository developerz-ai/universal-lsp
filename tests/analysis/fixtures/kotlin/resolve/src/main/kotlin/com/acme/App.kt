package com.acme

import com.acme.shapes.Circle
import kotlinx.coroutines.runBlocking

fun main() {
    val c = Circle(2.0)
    c.area()
    assist()
    describe(c)
}

fun describe(shape: com.acme.shapes.Shape): Double = shape.area()
