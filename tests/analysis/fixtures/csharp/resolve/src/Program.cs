using System;
using Acme.Shapes;

namespace Acme;

public static class Program
{
    public static void Main(string[] args)
    {
        Circle c = new Circle(2);
        c.Area();
        Helper.Assist();
        Describe(c);
        c.Doubled();
    }

    static double Describe(IShape shape) => shape.Area();
}

public static class Helper
{
    public static void Assist() {}
}
