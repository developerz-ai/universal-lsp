package com.example.shapes;

import java.util.List;
import java.util.ArrayList;

public interface Shape {
    double area();
}

public class Circle extends Base implements Shape {
    private final double radius;

    public Circle(double radius) {
        this.radius = radius;
    }

    @Override
    public double area() {
        return Math.PI * radius * radius;
    }

    public static List<Shape> many() {
        List<Shape> out = new ArrayList<>();
        out.add(new Circle(1.0));
        return out;
    }
}

class CircleTest {
    @Test
    void areaIsPositive() {
        assertTrue(new Circle(2.0).area() > 0);
    }
}
