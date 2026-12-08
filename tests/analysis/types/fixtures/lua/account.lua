local Account = {}
Account.__index = Account

function Account.new(balance)
  local self = setmetatable({}, Account)
  self.balance = balance
  return self
end

function Account:deposit(amount)
  self.balance = self.balance + amount
  return self.balance
end

local acc = Account.new(100)
local after = acc:deposit(5)

local config = { name = "app", retries = 3, nested = { debug = true } }
local retries = config.retries
local label = config.name .. "!"

local function id(x)
  return x
end

local n = id(1)
local s = id("s")

local mixed = 1
mixed = "now a string"

for i, v in ipairs({ 1, 2 }) do
  local twice = i * 2
end

return Account
