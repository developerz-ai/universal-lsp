-- An example community plugin: Starlark, the configuration language of Bazel
-- BUILD files and .bzl extensions. Not an official plugin: it lives outside
-- plugins/, as a third party's would, and
-- tests/plugins/community_plugins_test.cpp loads it through the real loader.
-- Walkthrough: docs/plugins/authoring.md#a-community-plugin-end-to-end.
--
-- Starlark is a dialect of Python, so it rides the Python grammar the engine
-- ships (a plugin cannot bring its own grammar yet). Every key:
-- docs/plugins/schema.md.
return {
  name = "starlark",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Starlark (Bazel BUILD files and .bzl extensions), example community plugin",

  languages = {
    {
      id = "starlark",
      -- `.bazel` covers BUILD.bazel, WORKSPACE.bazel and MODULE.bazel.
      extensions = { ".bzl", ".star", ".bazel" },
      filenames = { "BUILD", "WORKSPACE" },
      aliases = { "bzl", "bazel" },
    },
  },

  grammar = { official = "python" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
  },

  -- A `_name` in a .bzl file cannot be load()ed by another file.
  extraction = { name_visibility = "underscore_is_private" },

  -- A name another file defines needs a load(); everything else is a builtin
  -- (native rules, `glob`, `select`) that no workspace file defines.
  receivers = { unseen_names = "module" },

  completion = {
    keywords = { "def", "return", "if", "elif", "else", "for", "in", "not", "and", "or", "pass" },
    snippets = {
      { label = "load", body = 'load("${1://pkg:defs.bzl}", "${2:symbol}")$0', detail = "load a symbol" },
      { label = "rule", body = '${1:name} = rule(\n\timplementation = ${2:_impl},\n\tattrs = {$0},\n)' },
    },
  },
}
