struct Row: Hashable, Comparable {
    @discardableResult func grade() -> Int { return 1 }
    static func < (a: Row, b: Row) -> Bool { return false }
}

struct Other {
    func grade() -> Int { return 2 }
}
