<?php
// What each construct of PHP is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
namespace Example\Shop; // defs: module Example\Shop

const VERSION = '1.0'; // defs: constant Example\Shop\VERSION

interface Shape // defs: interface Example\Shop\Shape
{
    public const SIDES = 4; // defs: constant Example\Shop\Shape::SIDES

    public function area(): float; // defs: method Example\Shop\Shape::area
}

// Its members are copied into the classes that use it; no value is of its type.
trait Describes // defs: class Example\Shop\Describes
{
    protected string $prefix = ''; // defs: field Example\Shop\Describes::prefix

    public function describe(): string // defs: method Example\Shop\Describes::describe
    {
        return $this->prefix;
    }
}

enum Color: string // defs: enum Example\Shop\Color
{
    case Red = 'r'; // defs: enum_member Example\Shop\Color::Red
    const DEFAULT = self::Red; // defs: constant Example\Shop\Color::DEFAULT

    public function label(): string // defs: method Example\Shop\Color::label
    {
        return $this->name;
    }
}

abstract class Base implements Shape // defs: class Example\Shop\Base
{
    use Describes;

    public const LIMIT = 8; // defs: constant Example\Shop\Base::LIMIT
    protected static int $count = 0; // defs: field Example\Shop\Base::count

    public function __construct( // defs: method Example\Shop\Base::__construct
        protected readonly int $side, // defs: field Example\Shop\Base::side
    ) {
    }
}

function total(array $shapes): float // defs: function Example\Shop\total
{
    $sum = 0;
    return $sum;
}
