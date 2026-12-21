// Arrays, dictionaries and strings are values: writing an element, or calling
// a method that changes one in place, writes the property that holds it.
final class Log {
    func append(_ text: String) {}
}

struct Order {
    var lines: [Int] = []
    var totals: [String: Int] = [:]
    var grid: [[Int]] = []
    var tags: Set<String> = []
    var log = Log()

    mutating func add(_ l: Int) {
        self.lines[0] = l
        self.totals["a"] += l
        self.grid[0][1] = l
        lines[1] = l
        self.lines.append(l)
        self.tags.insert("new")
        self.log.append("added")
    }

    func count() -> Int {
        var copy = self.lines
        copy.append(1)
        return copy.count
    }
}
