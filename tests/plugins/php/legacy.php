<?php
// A file with no namespace: what it defines is global
define('SHOP_DEBUG', false);
define('Example\Util\QUALIFIED', 1);

function shop_debug(): bool
{
    return SHOP_DEBUG;
}
