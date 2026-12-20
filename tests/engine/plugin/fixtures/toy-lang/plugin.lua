-- A community-style plugin, loaded from a path (spec phase 13): a made-up
-- language that borrows the Lua grammar, with one Lua callback.
return {
  name = "toy-lang",
  version = "1.2.3",
  engine = ">=0.0",
  description = "toy language for the plugin system tests",

  languages = {
    { id = "toy", extensions = { ".toy", ".toy.txt" }, filenames = { "Toyfile" }, shebangs = { "toy" } },
  },

  grammar = { official = "lua" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "(identifier) @variable",
  },

  imports = {
    calls = { "use" },
    wildcard = true, -- `use` brings every top-level name of the file into scope
    resolvers = {
      { kind = "relative", suffixes = { ".toy" } },
      {
        kind = "callback",
        fn = function(spec, importing_file)
          if spec:sub(1, 1) == "@" then
            return "vendor/" .. spec:sub(2) .. ".toy"
          end
          return nil
        end,
      },
    },
  },
}
