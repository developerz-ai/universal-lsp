<?php

namespace Acme\Tests\Shapes;

use Acme\Shapes\Circle;
use PHPUnit\Framework\TestCase;

class CircleTest extends TestCase
{
    public function testArea(): void
    {
        $circle = new Circle(1.0);
        $this->assertSame(1.0, $circle->area());
    }
}
