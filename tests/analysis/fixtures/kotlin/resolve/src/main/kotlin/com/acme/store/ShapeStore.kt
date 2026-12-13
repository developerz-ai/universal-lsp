package com.acme.store

import com.acme.shapes.Circle as Round
import com.acme.shapes.Shape

class ShapeStore(private val inner: Shape) : BaseStore<Shape>(), Shape by inner {
    fun save() {
        audit()
        val round = Round(1.0)
        round.scale()
    }
}

fun fill() {
    val store = BaseStore<Shape>()
    store.audit()
}

fun refill() {
    BaseStore<Shape>().audit()
}
