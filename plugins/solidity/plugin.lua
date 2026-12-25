-- The official Solidity plugin. Tier: syntax (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (the grammar's
-- tags.scm, adapted). An import names a file: relative to the importing file,
-- or from the project root / node_modules (`@openzeppelin/...`). Foundry
-- remappings are not read; an import they redirect stays unresolved.
-- Every key: docs/plugins/schema.md.
return {
  name = "solidity",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Solidity",

  languages = {
    { id = "solidity", extensions = { ".sol" }, aliases = { "sol" } },
  },

  grammar = { official = "solidity" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  -- A contract's functions and state variables are in scope bare in its functions.
  receivers = { implicit_self = true, unseen_names = "candidates" },

  extraction = {
    keywords = {
      { token = "abstract", modifiers = { "abstract" } },
    },
  },

  imports = {
    resolvers = {
      { kind = "relative", suffixes = { ".sol" } },
      { kind = "rooted", roots = { "", "node_modules/" }, suffixes = { ".sol" } },
    },
  },

  tests = { files = { "*.t.sol" } },
}
