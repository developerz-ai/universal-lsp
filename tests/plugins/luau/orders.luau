--!strict
local Money = require("./money")
local Pricer = require("../lib/pricer")

export type Line = {
	sku: string,
	quantity: number,
}

type Status = "open" | "paid"

local Order = {}
Order.__index = Order

local DEFAULT_REGION = "eu"

local function region(): string
	return DEFAULT_REGION
end

function Order.new(customer: string)
	local self = setmetatable({}, Order)
	self.customer = customer
	self.lines = {} :: { Line }
	return self
end

function Order:add(line: Line)
	table.insert(self.lines, line)
end

function Order:price(): number
	local rate = if region() == "eu" then 10 else 12
	return Money.round(#self.lines * rate)
end

function total(order): number
	return Pricer.apply(order:price())
end

return Order
