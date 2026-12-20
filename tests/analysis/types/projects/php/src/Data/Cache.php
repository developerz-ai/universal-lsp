<?php

namespace Shop\Data;

class Cache extends Base
{
    public function get(string $key): string
    {
        return $key;
    }

    public function put(string $key): void
    {
    }

    public function flush(): void
    {
    }
}
