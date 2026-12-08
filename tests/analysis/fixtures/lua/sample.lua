local json = require("json")
require("strict")

local M = {}

--- Adds two numbers.
function M.add(a, b)
  return a + b
end

function M:describe()
  return json.encode({ name = self.name })
end

local function helper(x)
  return M.add(x, 1)
end

count = helper(2)

describe("M", function()
  it("adds", function()
    assert(M.add(1, 2) == 3)
  end)
end)

return M
