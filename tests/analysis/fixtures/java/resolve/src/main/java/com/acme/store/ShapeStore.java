package com.acme.store;

import com.acme.shapes.Circle;
import com.acme.shapes.Shape;

public class ShapeStore extends BaseStore<Shape> {
    void save(Object item) {
        audit();
        var circle = new Circle();
        circle.area();
        Shape shape = new Circle();
        shape.area();
        if (item instanceof Circle found) {
            found.area();
        }
    }
}
