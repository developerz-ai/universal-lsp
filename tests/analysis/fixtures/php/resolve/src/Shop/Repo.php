<?php

namespace Acme\Shop;

class Model
{
    public static function make(): void
    {
    }

    public function save(): void
    {
    }
}

class Repo extends Model
{
    public function find(int $id): void
    {
    }

    public function save(): void
    {
        parent::save();
        static::make();
    }
}

class Ledger
{
    public function find(int $id): void
    {
    }
}
