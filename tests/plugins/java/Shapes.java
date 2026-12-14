package com.example.shapes;

import java.util.ArrayList;
import java.util.List;
import org.junit.jupiter.api.Test;

@interface Audited {
    String value() default "";
}

sealed interface Shape extends Comparable<Shape> permits Circle, Square {
    int SIDES = 4;

    double area();
}

enum Color {
    RED,
    GREEN;

    Color next() {
        return RED;
    }
}

record Point(int x, int y) {
    Point {
        check(x);
    }

    static void check(int value) {}

    static Point origin() {
        return new Point(0, 0);
    }
}

class Store<T> {
    void put(T item) {}
}

@Audited("shape")
final class Circle implements Shape {
    private Store<Point> store;

    Circle(Store<Point> store) {
        this.store = store;
    }

    public double area() {
        return 1;
    }

    public int compareTo(Shape other) {
        return 0;
    }
}

final class Square extends Store<Shape> implements Shape {
    public double area() {
        return 2;
    }

    public int compareTo(Shape other) {
        return 0;
    }
}

class Canvas {
    private final List<Shape> shapes = new ArrayList<>();

    void draw(Object target) {
        var circle = new Circle(new Store<Point>());
        circle.area();
        if (target instanceof Circle found) {
            found.area();
        }
        try (Resource resource = open()) {
            resource.read();
        }
        switch (target) {
            case Square square -> square.area();
            case Point(int left, int top) -> paint(left, top);
            default -> {}
        }
        shapes.forEach(this::paintOne);
        shapes.stream().map(Circle::area);
        Canvas.run(Canvas::new);
    }

    private void paintOne(Shape shape) {}

    private void paint(int left, int top) {}

    static void run(Object factory) {}

    @GetMapping({"/a", "/b"})
    void both() {}

    @RequestMapping(path = {"/c"})
    void one() {}
}

class Pair {
    int first, second;

    boolean same(Object other) {
        return other instanceof Pair pair && pair.holds(first);
    }

    boolean holds(int value) {
        return value == second;
    }
}
