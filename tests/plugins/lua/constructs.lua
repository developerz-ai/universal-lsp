--- Everyday Lua: every form a definition, an import or a use takes.
local json = require("json")
local store = require "shop.store"
local insert, concat = table.insert, table.concat
local ok, socket = pcall(require, "socket")

LIMIT = 8
local DEFAULT <const> = "shape"

local M = {}
M.version = "1.0"
M.kinds = { square = 1, circle = 2 }

---@class Shape
local Shape = {}
Shape.__index = Shape

function Shape.new(side)
  local self = setmetatable({}, Shape)
  self.side = side
  return self
end

function Shape:area()
  return self.side ^ 2
end

function Shape:describe(prefix, ...)
  local parts = { prefix or DEFAULT, ... }
  insert(parts, tostring(self:area()))
  return concat(parts, " ")
end

local Square = setmetatable({}, { __index = Shape })

function Square.new(side)
  local self = Shape.new(side)
  return setmetatable(self, { __index = Square })
end

local function helper(a, b)
  local function inner(x)
    return x + a
  end
  return inner(b)
end

local double = function(v)
  return v * 2
end

M.total = function(shapes)
  local sum = 0
  for index, shape in ipairs(shapes) do
    sum = sum + double(shape:area())
  end
  for i = 1, LIMIT do
    sum = helper(sum, i)
  end
  return sum
end

function M.nested.deep.save(shape)
  local encoded = json.encode({ side = shape.side })
  return store.put(encoded, function(err)
    if err then error(err) end
  end)
end

function global_helper()
  repeat
    local done = M.total({}) > 0
  until done
  goto finish
  ::finish::
  return socket and ok
end

local n = 0
n = 1
M.version = "2.0"
LIMIT = 9

return M
