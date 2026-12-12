using Acme.Shapes;
using Xunit;

namespace Acme.Tests;

public class CircleTests
{
    [Fact]
    public void Area()
    {
        var circle = new Circle(1);
        Assert.Equal(1, circle.Area());
    }
}
