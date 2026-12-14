<?php

namespace Shop\Catalog;

use PHPUnit\Framework\Attributes\Test;
use Doctrine\ORM\Mapping as ORM;

require_once "lib/money.php";

enum Status: string
{
    case Open = 'open';
    case Sold = 'sold';
}

class Item extends Model
{
    const LIMIT = 10;

    protected $table = 'items';

    public function status(): Status
    {
        return Status::Open;
    }

    public function limit(): int
    {
        return self::LIMIT;
    }

    public function same(mixed $other): bool
    {
        return $other instanceof Item;
    }
}

#[ORM\Entity]
#[ORM\Table(name: 'orders')]
class Order
{
    public function total(?Item $item): ?int
    {
        return $item?->limit();
    }

    public function items(): array
    {
        return $this->hasMany(Item::class);
    }
}

class ItemController
{
    public function index(): array
    {
        return DB::table("items")->get();
    }
}

class CatalogTest extends TestCase
{
    #[Test]
    public function it_finds_an_item(): void
    {
        $item = new Item();
        $item->limit();
    }

    #[Test]
    public function testIsCountedOnce(): void
    {
    }
}

Schema::create('items', function (Blueprint $table) {
    $table->id();
});

Route::get("/items", [ItemController::class, 'index']);
Route::middleware('auth')->get('/items/{id}', [ItemController::class, 'show']);
Route::prefix('admin')->middleware('auth')->post('/items', [ItemController::class, 'store']);
Route::resource('photos', PhotoController::class);

describe('catalog', function () {
    it('lists items', function () {
        expect(getenv("CATALOG_REGION"))->toBe('eu');
    });

    test("has a limit", fn () => Item::LIMIT);
});
