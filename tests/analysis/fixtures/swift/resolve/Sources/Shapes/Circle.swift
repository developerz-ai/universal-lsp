public final class Circle: Shape {
    private let radius: Double

    public init(radius: Double) {
        self.radius = radius
    }

    public func area() -> Double {
        return scale() * radius
    }

    func scale() -> Double {
        return 1
    }
}
