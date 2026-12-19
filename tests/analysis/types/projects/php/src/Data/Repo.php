<?php

namespace Shop\Data;

class Repo
{
    public ?Cache $cache = null;

    public function __construct(private readonly Store $store, Cache $plain)
    {
        $this->cache = $plain;
    }

    public function find(string $id): ?Store
    {
        return $this->store;
    }

    public function spare()
    {
        return new Cache();
    }

    public function save(string $id): void
    {
        $this->store->put($id);
        $this->find($id)?->put($id);
        $this->cache->put($id);
    }
}

function open(): Repo
{
    return new Repo(Store::shared(), new Cache());
}
