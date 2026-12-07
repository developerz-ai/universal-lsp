package shop.orders

import kotlin.test.Test
import kotlin.test.assertEquals

interface Pricer {
    fun price(order: Order): Int
}

enum class Status { OPEN, PAID }

data class Line(val sku: String, val quantity: Int)

typealias Lines = List<Line>

const val DEFAULT_REGION = "eu"

object Regions {
    fun current(): String = System.getenv("SHOP_REGION") ?: DEFAULT_REGION
}

class Order(val customer: String) {
    private val lines = mutableListOf<Line>()
    var status: Status = Status.OPEN

    fun add(line: Line) {
        lines.add(line)
    }

    companion object {
        fun open(customer: String): Order = Order(customer)
    }
}

class FlatPricer : Pricer {
    override fun price(order: Order): Int {
        return if (Regions.current() == "eu") 10 else 12
    }
}

fun total(pricer: Pricer, order: Order): Int = pricer.price(order)

class OrderTest {
    @Test
    fun addsALine() {
        val order = Order.open("ada")
        order.add(Line("sku-1", 2))
        assertEquals(10, total(FlatPricer(), order))
    }
}
