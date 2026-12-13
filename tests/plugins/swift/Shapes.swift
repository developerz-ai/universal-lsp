import Foundation

protocol Shape {
    associatedtype Scale
    var sides: Int { get }
    init(scale: Int)
    func area() -> Double
}

enum Color {
    case red, green
    case custom(Int)

    static let fallback = 1
    var hex: String { "#" }

    func next() -> Color {
        return .red
    }
}

class Store<T> {
    func put(_ item: T) {}
}

actor Bank {
    subscript(index: Int) -> Int { index }

    deinit {
        let closing = 1
        close(closing)
    }
}

struct Circle {
    func area() -> Double { 1 }
}

extension Circle {
    struct Box {
        func fit() {}
    }

    init(diameter: Int) {
        self.init()
    }

    var double: Double { area() * 2 }

    func grow() {}
}

extension Circle.Box {
    func shrink() {}
}

final class Canvas {
    private let queue = DispatchQueue(label: "canvas")

    func draw(_ points: [Int: Int], _ color: Color, _ shape: Circle?) {
        let store = Store<Circle>()
        store.put(Circle(diameter: 2))
        let (width, height) = pair()
        for (x, y) in points {
            paint(x, y)
        }
        if let found = shape {
            found.grow()
        }
        while let more = next() {
            more.grow()
        }
        switch color {
        case .custom(let rgb):
            paint(rgb, width)
        case let .other(left, right):
            paint(left, right)
        default:
            break
        }
        do {
            try run()
        } catch let failure as NSError {
            paint(failure.code, height)
        }
        queue.async {
            self.paint(1, 2)
        }
        flush { self.paint(3, 4) }
    }

    private func paint(_ x: Int, _ y: Int) {}
}

@main
struct App {
    static func main() {
        let database = Environment.get("DATABASE_URL")
    }
}
