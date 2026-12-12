<?php

namespace Acme\Shapes;

require_once 'Shape.php';

class Circle implements Shape
{
    public function __construct(private float $radius)
    {
    }

    public function area(): float
    {
        return $this->scale() * $this->radius;
    }

    private function scale(): float
    {
        return 1.0;
    }
}
