<?php
// Everyday PHP: every form a definition, a use or a call takes.
declare(strict_types=1);

namespace Example\Shop;

use Example\Store\Repo;
use Example\Store\Record as Row;
use Example\Kinds\{Kind, Level as Lvl};
use function Example\Util\helper;
use function Example\Util\{first, second as other};
use const Example\Util\LIMIT;

require_once __DIR__ . '/bootstrap.php';
include 'config.php';

const VERSION = '1.0';
define('SHOP_DEBUG', false);
define('Example\\Util\\QUALIFIED', 1);

interface Shape extends \Stringable
{
    public const SIDES = 4;

    public function area(): float;

    public static function unit(): static;
}

trait Describes
{
    protected string $prefix = 'shape';
    private static int $described = 0;

    public function describe(): string
    {
        self::$described++;
        return $this->prefix . ' ' . $this->area();
    }

    abstract public function area(): float;

    public static function described(): int
    {
        return self::$described;
    }
}

trait Scales
{
    public function scale(float $factor): static
    {
        return $this;
    }
}

enum Color: string implements \JsonSerializable
{
    case Red = 'r';
    case Green = 'g';

    const DEFAULT = self::Red;

    public function label(): string
    {
        return match ($this) {
            self::Red => 'red',
            self::Green => 'green',
        };
    }

    public function jsonSerialize(): string
    {
        return $this->value;
    }
}

enum Status
{
    case Open;
    case Closed;
}

#[\Attribute(\Attribute::TARGET_METHOD)]
final class Audited
{
    public function __construct(public readonly string $value = '') {}
}

abstract class Base implements Shape
{
    use Describes, Scales {
        Describes::describe as protected baseDescribe;
        Scales::scale insteadof Describes;
    }

    public const LIMIT = 8;
    protected static int $count = 0;
    private array $cache = [];
    public ?Row $row = null;
    public readonly string $name;
    var $legacy;

    public function __construct(protected readonly Repo $repo, string $name = 'base', private int $size = 1)
    {
        $this->name = $name;
        static::$count++;
    }

    abstract protected function make(float $size): static;

    public function __toString(): string
    {
        return $this->name;
    }

    public function __get(string $key): mixed
    {
        return $this->cache[$key] ?? null;
    }

    final public function with(callable $mapper): mixed
    {
        return $mapper($this->make(1.0));
    }
}

final class Square extends Base
{
    public function __construct(Repo $repo, private float $side = 1.0)
    {
        parent::__construct($repo, 'square');
    }

    public function area(): float
    {
        return $this->side ** 2;
    }

    public static function unit(): static
    {
        return new static(new Repo());
    }

    protected function make(float $size): static
    {
        return new self($this->repo, $size);
    }
}

#[Audited('total')]
function total(array $shapes, float $scale = 1.0, Shape ...$extra): float
{
    $double = fn(float $v): float => $v * 2;
    $scaled = function (Shape $shape) use ($scale, &$double): float {
        return $double($shape->area()) * $scale;
    };
    $sum = 0.0;
    foreach ($shapes as $index => $shape) {
        $sum += $scaled($shape) + $index;
    }
    [$head, $tail] = [first($extra), other($extra)];
    ['a' => $a, 'b' => $b] = helper();
    static $calls = 0;
    $key = 'a';
    [$key => $picked] = helper();
    global $registry;
    try {
        $anonymous = new class($sum) implements \Countable {
            public function __construct(private float $sum) {}

            public function count(): int
            {
                return (int) $this->sum;
            }
        };
        $sum += count($anonymous) + Base::LIMIT + LIMIT;
    } catch (\InvalidArgumentException | \TypeError $error) {
        throw new \RuntimeException('total', 0, $error);
    } finally {
        $calls++;
    }
    $kind = $head instanceof Square ? Kind::Square : Lvl::Low;
    return array_sum(array_map(fn(Shape $s) => $s->area(), $shapes)) + $sum;
}

function &reference(array &$items): array
{
    return $items;
}

if (!function_exists('Example\Shop\polyfill')) {
    function polyfill(): void {}
}

echo total([Square::unit()]), PHP_EOL;

class SendInvoice
{
    public function handle(): void {}
}

function pay($job): void
{
    SendInvoice::dispatch(1)->onQueue('low');
    dispatch(new SendInvoice(1));
    Bus::dispatchSync(new SendInvoice(1));
    $job->dispatch(1);
}
