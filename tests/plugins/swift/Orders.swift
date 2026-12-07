import Foundation
import XCTest

protocol Pricer {
    func price(_ order: Order) -> Int
}

enum Status {
    case open
    case paid
}

struct Line {
    let sku: String
    let quantity: Int
}

class Order {
    let customer: String
    private var lines: [Line] = []
    var status: Status = .open

    init(customer: String) {
        self.customer = customer
    }

    func add(_ line: Line) {
        lines.append(line)
    }

    static func region() -> String {
        return ProcessInfo.processInfo.environment["SHOP_REGION"] ?? "eu"
    }
}

extension Order {
    var isEmpty: Bool { lines.isEmpty }
}

struct FlatPricer: Pricer {
    func price(_ order: Order) -> Int {
        return Order.region() == "eu" ? 10 : 12
    }
}

func total(_ pricer: Pricer, _ order: Order) -> Int {
    return pricer.price(order)
}

final class OrderTests: XCTestCase {
    func testAddsALine() {
        let order = Order(customer: "ada")
        order.add(Line(sku: "sku-1", quantity: 2))
        XCTAssertEqual(total(FlatPricer(), order), 10)
    }
}
