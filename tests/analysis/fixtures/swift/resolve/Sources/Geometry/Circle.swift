public struct Circle {
    public func scale() -> Double {
        return 2
    }
}

protocol Scaled {}

extension Circle: Scaled {
    var label: Label { Label() }

    func doubled() -> Double {
        return scale() * 2
    }
}

struct Label {
    func text() {}
}

struct Tag {
    func text() {}
}

func printTags(_ tags: [Tag]) {
    for label in tags {
        label.text()
    }
}
