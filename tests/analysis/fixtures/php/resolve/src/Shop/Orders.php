<?php

namespace Acme\Shop;

require_once __DIR__ . '/Repo.php';

use Acme\Shapes\{Circle, Shape as Outline};

class Orders
{
    public function __construct(private Repo $repo, private ?Ledger $ledger)
    {
    }

    public function load(int $id): Outline
    {
        $this->repo->find($id);
        $this->ledger?->find($id);
        return new Circle(1.0);
    }
}
