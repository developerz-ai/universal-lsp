-- The official Clojure plugin. Tier: syntax. Definitions and references
-- come from queries/tags.scm, authored here (tree-sitter-clojure ships none):
-- the core def macros matched by name. (:require [a.b]) resolves to a/b.clj
-- under src/ and test/; a namespace with a dash (my-app.core lives in
-- my_app/core.clj) stays unresolved, since a resolver table cannot rewrite
-- it. Every key: docs/plugins/schema.md.
return {
  name = "clojure",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Clojure, ClojureScript and EDN",

  languages = {
    {
      id = "clojure",
      extensions = { ".clj", ".cljs", ".cljc", ".edn", ".bb" },
      shebangs = { "clojure", "clj", "bb" },
      aliases = { "clj", "cljs", "edn" },
    },
  },

  grammar = { official = "clojure" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  extraction = {
    keywords = { { token = "defn-", visibility = "private" } },
  },

  imports = {
    resolvers = {
      {
        kind = "module",
        separator = ".",
        roots = { "src/", "test/", "" },
        suffixes = { ".clj", ".cljc", ".cljs" },
      },
    },
  },

  tests = { files = { "*_test.clj", "*_test.cljs", "*_test.cljc" } },
}
