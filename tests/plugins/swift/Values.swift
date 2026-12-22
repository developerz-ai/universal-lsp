// Arrays, dictionaries and strings are values: writing an element, or calling
// a method that changes one in place, writes the property that holds it. A
// class is no value: setting an element of one reads the property.
final class Log {
    func append(_ text: String) {}
}

final class Memo {
    subscript(key: String) -> Int {
        get { 0 }
        set {}
    }
}

struct Order {
    var lines: [Int] = []
    var totals: [String: Int] = [:]
    var grid: [[Int]] = []
    var cube: [[[Int]]] = []
    var tags: Set<String> = []
    var log = Log()
    let memo = Memo()

    mutating func add(_ l: Int) {
        self.lines[0] = l
        self.totals["a", default: 0] += l
        self.grid[0][1] = l
        self.cube[0][1][2] = l
        lines[1] = l
        self.lines.append(l)
        self.tags.insert("new")
        self.log.append("added")
        self.totals.updateValue(l, forKey: "b")
        self.memo["last"] = l
    }

    func count() -> Int {
        var copy = self.lines
        copy.append(1)
        return copy.count
    }
}
