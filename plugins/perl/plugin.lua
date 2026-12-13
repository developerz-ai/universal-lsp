-- The official Perl plugin. Level: T1+tags. Definitions and references come
-- from queries/tags.scm, authored here (tree-sitter-perl ships none).
-- `use A::B` resolves to A/B.pm under lib/ and the root; `require "x.pl"`
-- from the root, lib/ and the requiring file's dir. @INC edits (`use lib`)
-- are not followed. Every key: docs/plugins/schema.md.
return {
  name = "perl",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Perl 5 (Test::More)",

  languages = {
    {
      id = "perl",
      extensions = { ".pl", ".pm", ".t", ".psgi" },
      filenames = { "cpanfile", "Makefile.PL", "Build.PL" },
      shebangs = { "perl" },
      aliases = { "pl" },
    },
  },

  grammar = { official = "perl" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  extraction = {
    qualifier = "::",
    name_visibility = "underscore_is_private",
  },

  imports = {
    nodes = { "use_statement", "require_expression" },
    resolvers = {
      { kind = "module", separator = "::", roots = { "lib/", "" }, suffixes = { ".pm" } },
      { kind = "rooted", roots = { "", "lib/" } },
      { kind = "relative" },
    },
  },

  test_markers = {
    files = { "t/**/*.t", "xt/**/*.t" },
    calls = { "subtest" },
  },

  entrypoints = { files = { "bin/*", "script/*", "app.psgi" } },
}
