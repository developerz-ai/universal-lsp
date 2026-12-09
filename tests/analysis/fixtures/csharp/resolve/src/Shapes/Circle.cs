namespace Acme.Shapes;

public class Circle : IShape
{
    private readonly double _radius;

    public Circle(double radius)
    {
        _radius = radius;
    }

    public double Area()
    {
        return Scale() * _radius;
    }

    double Scale() => 1;
}
