import Geometry

class BaseStore<T> {
    func audit() {}
}

final class ShapeStore: BaseStore<Circle> {
    func save() {
        audit()
        let circle = Circle()
        _ = circle.scale()
    }
}

func fill() {
    let store = BaseStore<Circle>()
    store.audit()
}
