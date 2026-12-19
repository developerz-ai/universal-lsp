<?php

namespace Shop\Data;

class Store extends Base
{
    private static ?Store $shared = null;

    public static function shared(): self
    {
        self::$shared ??= new self();
        return self::$shared;
    }

    public function get(string $key): string
    {
        return $key;
    }

    public function put(string $key): void
    {
        $this->get($key);
    }
}
