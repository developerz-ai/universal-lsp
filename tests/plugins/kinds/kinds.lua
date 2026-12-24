-- What each construct of Lua is (docs/plugins/kinds.md). After `defs:`, the
-- definitions named on that line; a line without it has none (kinds_test.cpp).
local helper = require("helper")

local LIMIT <const> = 8 -- defs: constant LIMIT
local count = 0 -- defs: variable count
name = "shop" -- defs: variable name

local M = {} -- defs: variable M
M.version = "1.0" -- defs: field M.version

local Shape = {} -- defs: variable Shape
Shape.__index = Shape

function Shape.new(side) -- defs: function Shape.new
  return setmetatable({ side = side }, Shape)
end

function Shape:area() -- defs: method Shape.area
  return self.side * self.side
end

function M.total(shapes) -- defs: function M.total
  local function add(a, b) -- defs: function M.total.add
    return a + b
  end
  return add(#shapes, count)
end

local double = function(v) -- defs: function double
  return v * LIMIT
end

local handlers = { -- defs: variable handlers
  start = function() end, -- defs: method handlers.start
}

return M, helper, double, handlers
