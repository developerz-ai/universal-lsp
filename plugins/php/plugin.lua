-- The official PHP plugin. Level: T1+tags (ADR 0005): highlights, folds,
-- outline, and definitions/references from queries/tags.scm (the grammar's
-- tags.scm, adapted). The grammar is `php`: PHP with the HTML around `<?php`.
-- require/include name a file and resolve below; `use` names a class through
-- the autoloader and stays unresolved.
-- Every key: docs/plugins/schema.md.
return {
  name = "php",
  version = "0.1.0",
  engine = ">=0.0",
  description = "PHP 7-8",

  languages = {
    { id = "php", extensions = { ".php", ".phtml" }, filenames = { "artisan" }, shebangs = { "php" } },
  },

  grammar = { official = "php" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = {
    qualifier = "::",
    keywords = {
      { token = "public", visibility = "public" },
      { token = "protected", visibility = "protected" },
      { token = "private", visibility = "private" },
      { token = "static", modifiers = { "static" } },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "final", modifiers = { "final" } },
      { token = "readonly", modifiers = { "readonly" } },
    },
  },

  -- require 'lib/x.php': from the requiring file's dir, then the project root.
  imports = {
    nodes = {
      "require_expression",
      "require_once_expression",
      "include_expression",
      "include_once_expression",
    },
    resolvers = {
      { kind = "relative", suffixes = { ".php" } },
      { kind = "rooted", suffixes = { ".php" } },
    },
  },

  -- PHPUnit.
  test_markers = {
    files = { "tests/**/*Test.php", "test/**/*Test.php" },
    function_prefixes = { "test" },
  },

  entrypoints = { files = { "index.php", "public/index.php", "artisan", "bin/*" } },

  string_literals = {
    { kind = "env_var", calls = { "getenv", "env" } },
  },
}
