<?php

require __DIR__ . '/../vendor/autoload.php';
require_once 'src/Shapes/Circle.php';

use Acme\Shapes\Circle;

$c = new Circle(2.0);
$c->area();
Acme\Shapes\describe($c);
