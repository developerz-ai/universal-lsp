// What each construct of Swift is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
typealias Id = String // defs: type Id

let limit = 8 // defs: constant limit
var count = 0 // defs: variable count
var total: Int { count + limit } // defs: variable total

enum Color: String { // defs: enum Color
    case red, green // defs: enum_member Color.red | enum_member Color.green
    static let first = Color.red // defs: constant Color.first
    func next() -> Color { .green } // defs: method Color.next
}

protocol Shape { // defs: interface Shape
    associatedtype Unit // defs: type Shape.Unit
    var sides: Int { get } // defs: field Shape.sides
    func area() -> Double // defs: method Shape.area
}

struct Point { // defs: struct Point
    let x: Double // defs: field Point.x
    static var uses = 0 // defs: field Point.uses
}

actor Store { // defs: class Store
    private var items: [Id] = [] // defs: field Store.items
}

class Base { // defs: class Base
    static let shared = Base() // defs: constant Base.shared
    var label = "" // defs: field Base.label
    init() {} // defs: method Base.init
    deinit {} // defs: method Base.deinit
    subscript(at: Int) -> Int { at } // defs: method Base.subscript
    struct Options {} // defs: struct Base.Options
}

extension Base {
    static let maximum = 16 // defs: constant Base.maximum
    var twice: Int { 2 } // defs: field Base.twice
    func reset() { label = "" } // defs: method Base.reset
    enum Kind { case plain } // defs: enum Base.Kind | enum_member Base.Kind.plain
}

func run(shapes: [Id]) -> Int { // defs: function run
    let step = 1
    return shapes.count + step
}
