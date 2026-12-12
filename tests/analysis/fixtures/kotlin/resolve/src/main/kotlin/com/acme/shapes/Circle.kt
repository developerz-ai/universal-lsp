package com.acme.shapes

class Circle(private val radius: Double) : Shape {
    override fun area(): Double = scale() * radius

    fun scale(): Double = 1.0
}
