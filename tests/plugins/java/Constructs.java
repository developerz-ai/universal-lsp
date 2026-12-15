// Everyday Java: every form a definition, an import or a use takes.
package com.example.shop;

import java.util.List;
import java.util.function.*;
import static java.lang.Math.abs;
import static java.util.Objects.*;
import com.example.store.Repo;

public class Constructs {
    public static final int LIMIT = 8;
    private static int counter;
    protected final Repo repo;
    private List<Shape> shapes, extras;

    static {
        counter = 0;
    }

    {
        shapes = List.of();
    }

    public Constructs(Repo repo) {
        this.repo = requireNonNull(repo);
    }

    public sealed interface Shape permits Square, Circle {
        double PI = 3.14;

        double area();

        default String describe() {
            return "shape " + area();
        }

        static Shape unit() {
            return new Square(1);
        }
    }

    public record Square(double side) implements Shape {
        public Square {
            if (side < 0) throw new IllegalArgumentException("side");
        }

        @Override
        public double area() {
            return side * side;
        }
    }

    public static final class Circle implements Shape, Comparable<Circle> {
        private final double radius;

        Circle(double radius) {
            this.radius = radius;
        }

        @Override
        public double area() {
            return PI * radius * radius;
        }

        @Override
        public int compareTo(Circle other) {
            return Double.compare(radius, other.radius);
        }
    }

    public enum Color implements Supplier<String> {
        RED("r"),
        GREEN("g") {
            @Override
            public String get() {
                return "green";
            }
        };

        private final String code;

        Color(String code) {
            this.code = code;
        }

        public String get() {
            return code;
        }
    }

    @Retention(RetentionPolicy.RUNTIME)
    public @interface Audited {
        String value() default "";

        int level() default 1;
    }

    public abstract static class Base<T extends Shape> {
        protected abstract T make(double size);

        public <R> R with(Function<? super T, ? extends R> mapper) {
            return mapper.apply(make(1));
        }
    }

    @Audited("total")
    @SuppressWarnings({"unchecked", "rawtypes"})
    public double total(List<? extends Shape> items, double... weights) throws IllegalStateException {
        class Local {
            double twice(double v) {
                return v * 2;
            }
        }
        var local = new Local();
        BiFunction<Double, Double, Double> add = (a, b) -> a + b;
        Runnable hook = new Runnable() {
            @Override
            public void run() {
                counter++;
            }
        };
        double sum = 0;
        for (Shape item : items) {
            sum = add.apply(sum, local.twice(abs(item.area())));
        }
        try (var session = repo.open()) {
            session.save(sum);
        } catch (RuntimeException | Error error) {
            throw new IllegalStateException(error);
        } finally {
            hook.run();
        }
        return items.stream().mapToDouble(Shape::area).sum() + sum;
    }

    static int weight(int n) {
        final int ON = 1;
        switch (n) {
            case ON:
                return LIMIT;
            default:
                return 0;
        }
    }

    static int tone(Color color) {
        final int RED = 1;
        switch (color) {
            case RED:
                return RED;
            default:
                return 0;
        }
    }

    static String name(Object value) {
        return switch (value) {
            case Square square -> "square " + square.side();
            case Circle circle when circle.radius > 1 -> "big circle";
            default -> String.valueOf(value);
        };
    }

    public static void main(String[] args) {
        System.out.println(name(Shape.unit()));
    }
}

interface Visitor<R> {
    R visit(Constructs.Shape shape);
}
