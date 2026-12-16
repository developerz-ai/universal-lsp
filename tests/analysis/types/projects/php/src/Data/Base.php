<?php

namespace Shop\Data;

abstract class Base
{
    public function tag(string $name): static
    {
        return $this;
    }

    public function flush(): void
    {
    }
}
