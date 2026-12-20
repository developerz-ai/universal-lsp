<?php

namespace Shop\Reports;

use Shop\Data\{Cache, Repo, Store as Shelf};

use function Shop\Data\open;

class Report
{
    private Repo $repo;
    private Shelf $shelf;
    private $loose;

    public function __construct(Repo $repo, Shelf $shelf, $loose)
    {
        $this->repo = $repo;
        $this->shelf = $shelf;
        $this->loose = $loose;
    }

    public function declared(): void
    {
        $this->shelf->get('a');
        $this->repo->cache->get('b');
        $this->repo->find('c')->get('c');
        $this->repo->find('d')?->put('d');
        $this->repo->spare()->put('e');
    }

    public function chained(): void
    {
        $this->shelf->tag('f')->get('f');
        Shelf::shared()->get('g');
        $this->repo->cache->tag('h')->flush();
        open()->find('i')->get('i');
    }

    public function local(bool $warm): void
    {
        $found = $this->repo->find('j');
        $found->get('j');
        $made = new Cache();
        $made->flush();
        $either = $warm ? $this->shelf : Shelf::shared();
        $either->put('k');
        $inner = function (Cache $cache) use ($found) {
            $cache->put('l');
            $found->put('l');
        };
        $inner($made);
    }

    public function open(bool $warm): void
    {
        $this->loose->get('m');
        $either = $warm ? $this->shelf : new Cache();
        $either->get('n');
        foreach ([$this->shelf] as $each) {
            $each->put('q');
        }
        [$first] = [$this->shelf];
        $first->put('r');
    }
}
