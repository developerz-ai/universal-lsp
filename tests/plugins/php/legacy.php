<?php
// A file with no namespace: what it defines is global
define('SHOP_DEBUG', false);
define('Example\Util\QUALIFIED', 1);
define(value: 'red', constant_name: 'COLOR');

function shop_debug(): bool
{
    return SHOP_DEBUG;
}

define("QUOTED", 2);
define(value: 3, constant_name: "NAMED");
define(constant_name: 'SIZE', value: 3);
define("SHOP_{$part}", 4);
define(value: "NOT_A_NAME", case_insensitive: true);
