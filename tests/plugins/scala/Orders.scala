package shop.orders

import scala.collection.mutable.ListBuffer
import org.scalatest.funsuite.AnyFunSuite

trait Pricer {
  def price(order: Order): Int
}

enum Status {
  case Open, Paid
}

case class Line(sku: String, quantity: Int)

object Regions {
  val Default = "eu"

  def current: String = sys.env.getOrElse("SHOP_REGION", Default)
}

class Order(val customer: String) {
  private val lines = ListBuffer.empty[Line]
  var status: Status = Status.Open

  def add(line: Line): Unit = {
    lines += line
  }
}

class FlatPricer extends Pricer {
  def price(order: Order): Int =
    if (Regions.current == "eu") 10 else 12
}

type Lines = List[Line]

def total(pricer: Pricer, order: Order): Int = pricer.price(order)

class OrderSuite extends AnyFunSuite {
  test("adds a line") {
    val order = new Order("ada")
    order.add(Line("sku-1", 2))
    assert(total(new FlatPricer, order) == 10)
  }
}
