<?php

namespace Acme\Shapes;

interface Shape
{
    public function area(): float;
}

function describe(Shape $shape): float
{
    return $shape->area();
}
