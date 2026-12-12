<?php

namespace Example\Shapes;

use ArrayObject;

interface Shape
{
    public function area(): float;
}

class Circle extends Base implements Shape
{
    private float $radius;

    public function __construct(float $radius)
    {
        $this->radius = $radius;
    }

    public function area(): float
    {
        return M_PI * $this->radius * $this->radius;
    }

    public static function many(): array
    {
        $out = new ArrayObject();
        $out->append(new Circle(1.0));
        return $out->getArrayCopy();
    }
}

class CircleTest extends TestCase
{
    public function testAreaIsPositive(): void
    {
        $c = new Circle(2.0);
        $this->assertTrue($c->area() > 0);
    }
}
