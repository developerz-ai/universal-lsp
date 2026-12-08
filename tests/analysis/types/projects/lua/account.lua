local Account = {}
Account.__index = Account

function Account.new(balance)
  local self = setmetatable({}, Account)
  self.balance = balance
  return self
end

function Account:deposit(amount)
  self.balance = self.balance + amount
end

local acc = Account.new(100)
acc:deposit(5)

return Account
