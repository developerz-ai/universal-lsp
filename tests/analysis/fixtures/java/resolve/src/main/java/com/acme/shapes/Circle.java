package com.acme.shapes;

public class Circle implements Shape {
    public double area() {
        return scale() * 2;
    }

    double scale() {
        return 1;
    }
}
