<?php

namespace Shop;

use Shop\Data\{Cache, Store as Shelf};

class Repo
{
    private static ?Repo $shared = null;
    public ?Cache $cache = null;

    public function __construct(private readonly Shelf $shelf, $loose)
    {
        $this->cache = new Cache();
    }

    public static function shared(): static
    {
        return new static(new Shelf(), 1);
    }

    public function find(string $id): ?Shelf
    {
        return $this->shelf;
    }

    public function spare()
    {
        return new Cache();
    }

    public function walk(array $rows, bool $warm): string
    {
        $found = $this->find('a');
        $either = $warm ? $this->cache : $this->spare();
        $mixed = $warm ? $this->cache : $found;
        foreach ($rows as $key => $row) {
            $row->touch();
        }
        $count = 0;
        $name = 'x';
        $name .= $count;
        $inner = fn (Shelf $s) => $s;
        return self::shared()->find('b')?->get("k{$name}") ?? $name;
    }
}

function open(): Repo
{
    $repo = Repo::shared();
    return $repo;
}

function shelf(): Shelf
{
    static $made;
    if (!$made) {
        $made = new Shelf();
    }
    return $made;
}

class Log
{
    public function add(string $line)
    {
    }

    public function both()
    {
        $this->add('one');
        $this->add(2);
    }
}
