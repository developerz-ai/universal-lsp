using System;
using System.Collections.Generic;

namespace Example.Shapes
{
    public interface IShape
    {
        double Area();
    }

    public class Circle : Base, IShape
    {
        private readonly double _radius;

        public Circle(double radius)
        {
            _radius = radius;
        }

        public double Area() => Math.PI * _radius * _radius;

        public static List<IShape> Many()
        {
            List<IShape> output = new List<IShape>();
            output.Add(new Circle(1.0));
            return output;
        }
    }

    public record Size(int Width, IShape Shape) : Base(Width)
    {
        public int Twice(int by) => Width * by;
    }

    public readonly record struct Point(double X, double Y);

    public class CircleTests
    {
        [Fact]
        public void AreaIsPositive()
        {
            var c = new Circle(2.0);
            Assert.True(c.Area() > 0);
        }
    }
}
