// Everyday Swift: every form a definition, an import or a use takes.
import Foundation
import struct Store.Record
@testable import Kinds

let limit = 8
var counter = 0
typealias Id = Int64
typealias Mapper<T> = (T) -> T

protocol Shape: AnyObject, CustomStringConvertible {
    associatedtype Unit
    var name: String { get }
    static var sides: Int { get }
    func area() -> Double
    mutating func scale(by factor: Double)
    init(side: Double)
}

extension Shape {
    var label: String { "\(name):\(Self.sides)" }

    func doubled() -> Double {
        area() * 2
    }
}

enum Event: Equatable {
    case started
    case moved(x: Int, y: Int)
    case named(String)
    indirect case chained(Event)

    static let initial = Event.started

    var isMove: Bool {
        if case .moved = self { return true }
        return false
    }
}

enum Color: String, CaseIterable {
    case red = "r", green = "g"
}

struct Point: Hashable {
    var x = 0.0
    var y = 0.0
    static let zero = Point()

    static func + (lhs: Point, rhs: Point) -> Point {
        Point(x: lhs.x + rhs.x, y: lhs.y + rhs.y)
    }

    subscript(index: Int) -> Double {
        index == 0 ? x : y
    }
}

@propertyWrapper
struct Clamped {
    var wrappedValue: Double
}

open class Base<T: Shape> {
    private var cache: [Id: T] = [:]
    public private(set) var label = ""
    lazy var total: Double = compute()
    weak var parent: Base?
    @Clamped var ratio: Double
    static var count = 0
    class var kind: String { "base" }

    var size: Int {
        get { cache.count }
        set { counter = newValue }
    }

    var observed = 0 {
        willSet { counter += 1 }
        didSet { counter -= 1 }
    }

    init(ratio: Double) {
        self.ratio = ratio
    }

    convenience init?() {
        self.init(ratio: 1)
    }

    deinit {
        Base.count -= 1
    }

    func compute() -> Double { 0 }

    class func make() -> Base? { nil }

    final func with<R>(_ mapper: (T) throws -> R) rethrows -> R? {
        try cache[0].map(mapper)
    }

    struct Options: OptionSet {
        let rawValue: Int
    }
}

final class Square: Base<Square>, Shape {
    typealias Unit = Double
    static let sides = 4
    let name: String
    private let side: Double

    required init(side: Double) {
        self.side = side
        self.name = "square"
        super.init(ratio: 1)
    }

    func area() -> Double { side * side }
    func scale(by factor: Double) {}
    override func compute() -> Double { area() }
    var description: String { name }
}

extension Square: Comparable {
    static func < (lhs: Square, rhs: Square) -> Bool { lhs.side < rhs.side }
}

extension Array where Element: Shape {
    func largest() -> Element? { self.max { $0.area() < $1.area() } }
}

actor Registry {
    private var shapes: [any Shape] = []

    func add(_ shape: some Shape) {
        shapes.append(shape)
    }
}

func load(repo: Repo, id: Id) async throws -> Record? {
    guard let row = try await repo.find(id) else { return nil }
    let (first, second) = repo.pair(id)
    return row
}

func total(_ shapes: [any Shape], extra: any Shape..., scale: Double = 1.0) -> Double {
    func scaled(_ shape: any Shape) -> Double { shape.area() * scale }

    let double: Mapper<Double> = { v in v * 2 }
    var sum = 0.0
    for (index, shape) in shapes.enumerated() {
        sum += double(scaled(shape)) + Double(index)
    }
    extra.forEach { sum += abs($0.doubled()) }
    switch shapes.first {
    case let square as Square:
        sum += square.area()
    case .none:
        break
    default:
        defer { counter += 1 }
    }
    do {
        try validate(sum)
    } catch let error as ShapeError {
        print(error)
    } catch {
        print(limit)
    }
    return shapes.map { $0.area() }.reduce(0, +) + sum
}

infix operator <>: AdditionPrecedence

#if DEBUG
func debugOnly() {}
#endif

@main
struct App {
    static func main() {
        print(total([Square(side: 1)]))
    }
}
