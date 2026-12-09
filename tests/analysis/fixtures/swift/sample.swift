import Foundation

protocol Shape {
    func area() -> Double
}

class Base {}

final class Circle: Base, Shape {
    private let radius: Double

    init(radius: Double) {
        self.radius = radius
    }

    func area() -> Double {
        return Double.pi * radius * radius
    }

    static func many() -> [Shape] {
        var out: [Shape] = []
        out.append(Circle(radius: 1))
        return out
    }
}

extension Circle {
    var diameter: Double { radius * 2 }
}

func largest(_ shapes: [Shape]) -> Shape? {
    var best: Shape? = nil
    for s in shapes where best == nil || s.area() > best!.area() {
        best = s
    }
    return best
}

final class CircleTests: XCTestCase {
    func testAreaIsPositive() {
        let c = Circle(radius: 2)
        XCTAssertTrue(c.area() > 0)
    }
}
