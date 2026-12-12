import XCTest
@testable import Shapes

final class CircleTests: XCTestCase {
    func testArea() {
        let circle = Circle(radius: 1)
        XCTAssertEqual(circle.area(), 1)
    }
}
