namespace Acme.Shapes;

public static class ShapeExtensions
{
    public static double Doubled(this IShape shape) => shape.Area() * 2;
}
