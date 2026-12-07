// SPDX-License-Identifier: MIT
pragma solidity ^0.8.20;

import "./Ownable.sol";
import {Math} from "./lib/Math.sol";

interface IPricer {
    function price(uint256 quantity) external view returns (uint256);
}

library Rates {
    function flat(uint256 quantity) internal pure returns (uint256) {
        return quantity * 10;
    }
}

function double(uint256 value) pure returns (uint256) {
    return value * 2;
}

contract Orders is Ownable, IPricer {
    enum Status { Open, Paid }

    struct Line {
        string sku;
        uint256 quantity;
    }

    event LineAdded(address indexed customer, string sku);

    error Empty();

    uint256 public constant LIMIT = 10;
    mapping(address => Line[]) private lines;

    modifier nonEmpty(uint256 quantity) {
        if (quantity == 0) revert Empty();
        _;
    }

    constructor() Ownable(msg.sender) {}

    function add(string calldata sku, uint256 quantity) external nonEmpty(quantity) {
        lines[msg.sender].push(Line(sku, quantity));
        emit LineAdded(msg.sender, sku);
    }

    function price(uint256 quantity) public pure override returns (uint256) {
        return double(Rates.flat(quantity));
    }
}

contract OrdersTest is Orders {
    function testPriceDoubles() public view {
        uint256 limit = vm.envUint("ORDER_LIMIT");
        assert(price(1) <= limit * 20);
    }
}
