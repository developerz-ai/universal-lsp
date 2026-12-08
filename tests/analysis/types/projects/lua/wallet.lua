local Wallet = {}
Wallet.__index = Wallet

function Wallet.new()
  return setmetatable({ coins = 0 }, Wallet)
end

function Wallet:deposit(coins)
  self.coins = self.coins + coins
end

local w = Wallet.new()
w:deposit(1)

local unknown_thing = _G.something
unknown_thing:deposit(2)

return Wallet
