local lapis = require("lapis")
local util = require("app.util")

local app = lapis.Application()

local M = {}

local function secret()
  return os.getenv("SECRET_KEY")
end

function M.render(name)
  return util.escape(name) .. secret()
end

function M:show(id)
  return M.render(id)
end

app:get("/users/:id", function(self)
  return M:show(self.params.id)
end)
app:match("user", "/u/:id", function() end)

describe("render", function()
  it("escapes", function()
    M.render("<b>")
  end)
end)

return M
