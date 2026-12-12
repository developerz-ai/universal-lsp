public protocol Shape {
    func area() -> Double
}

public func describe(_ shape: Shape) -> Double {
    return shape.area()
}
