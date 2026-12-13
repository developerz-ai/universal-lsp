-- What a bare name in another file can reach: `boot` alone.
function boot() end

local warm = function() end

local drain
drain = function() end

warm()
drain()

return {
  start = function() end,
}
