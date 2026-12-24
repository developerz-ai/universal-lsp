// What each construct of Java is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
package shop;

import java.util.List;

@interface Audited { // defs: interface Audited
    String value() default ""; // defs: method Audited.value
}

interface Shape { // defs: interface Shape
    int SIDES = 4; // defs: constant Shape.SIDES

    double area(); // defs: method Shape.area
}

enum Color { // defs: enum Color
    RED, // defs: enum_member Color.RED
    GREEN; // defs: enum_member Color.GREEN

    private static final Color FIRST = RED; // defs: constant Color.FIRST
    private int uses; // defs: field Color.uses

    Color next() { return GREEN; } // defs: method Color.next
}

record Point(double x, double y) { // defs: class Point | field Point.x | field Point.y
    static final Point ZERO = new Point(0, 0); // defs: constant Point.ZERO
}

abstract class Base<T> implements Shape { // defs: class Base
    public static final int LIMIT = 8; // defs: constant Base.LIMIT
    final static int TWICE = 16; // defs: constant Base.TWICE
    static int count; // defs: field Base.count
    private final T item; // defs: field Base.item

    Base(T item) { this.item = item; } // defs: method Base.Base

    static class Cursor { // defs: class Base.Cursor
        int at; // defs: field Base.Cursor.at
    }

    @Audited
    double total(List<Shape> shapes) { // defs: method Base.total
        final int step = 1;
        return shapes.size() + step + LIMIT;
    }
}
