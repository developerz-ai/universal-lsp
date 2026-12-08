<?php

namespace Shop\Orders;

require_once __DIR__ . '/money.php';
require 'lib/pricer.php';

use Shop\Money\Amount;

interface Pricer
{
    public function price(Order $order): int;
}

trait Loggable
{
    public function log(string $message): void
    {
        error_log($message);
    }
}

class Order implements Pricer
{
    use Loggable;

    const LIMIT = 10;

    private array $lines = [];

    public function __construct(private string $customer)
    {
    }

    public function add(string $sku, int $quantity): void
    {
        $this->lines[] = [$sku, $quantity];
        $this->log("added $sku");
    }

    public function price(Order $order): int
    {
        return count($this->lines) * region_rate();
    }

    public static function open(string $customer): Order
    {
        return new Order($customer);
    }
}

function region_rate(): int
{
    $region = getenv('SHOP_REGION');
    return $region === 'eu' ? 10 : 12;
}

$order = Order::open('ada');
$order->add('sku-1', 2);

class OrderTest extends TestCase
{
    public function testAddKeepsTheLine(): void
    {
        $this->assertSame(10, Order::open('ada')->price(new Order('bob')));
    }
}
