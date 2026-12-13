-- The official PowerShell plugin. Level: T1+tags.
-- Functions, filters, classes, methods and enums; commands and method
-- invocations are calls (queries/tags.scm, authored here: the grammar ships
-- no tags.scm). PowerShell names are case-insensitive and the engine matches
-- them as written: a call spelled in another case stays unresolved.
-- Reference: plugins/lua/plugin.lua; every key: docs/plugins/schema.md.
return {
  name = "powershell",
  version = "0.1.0",
  engine = ">=0.0",
  description = "PowerShell 5.1 and 7",

  languages = {
    {
      id = "powershell",
      extensions = { ".ps1", ".psm1", ".psd1" },
      shebangs = { "pwsh", "powershell" },
      aliases = { "pwsh", "ps1" },
    },
  },

  grammar = { official = "powershell" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  -- `. ./lib/common.ps1` and `Import-Module ./x.psm1` with a literal
  -- relative path, written with either slash.
  imports = {
    calls = { "Import-Module" },
    resolvers = {
      { kind = "relative" },
      { kind = "relative", separator = "\\" },
    },
  },

  test_markers = {
    files = { "**/*.Tests.ps1" },
    calls = { "Describe", "Context", "It" },
  },
}
