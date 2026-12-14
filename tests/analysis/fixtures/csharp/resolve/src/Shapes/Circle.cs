namespace Acme.Shapes;

public class Circle : IShape
{
    private readonly double _radius;

    public Circle(double radius)
    {
        this._radius = radius;
    }

    public double Area()
    {
        return Scale() * _radius;
    }

    double Scale() => Unit.One();
}
