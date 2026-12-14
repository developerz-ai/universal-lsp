-- The official CMake plugin. Level: T1+tags.
-- function()/macro() definitions, set()/option() variables and targets
-- (queries/tags.scm, authored here: the grammar ships no tags.scm);
-- `$ENV{NAME}` is an `env_var` literal.
-- Reference: plugins/lua/plugin.lua; every key: docs/plugins/schema.md.
return {
  name = "cmake",
  version = "0.1.0",
  engine = ">=0.0",
  description = "CMake",

  languages = {
    { id = "cmake", extensions = { ".cmake" }, filenames = { "CMakeLists.txt" } },
  },

  grammar = { official = "cmake" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "workspace" },

  -- include(x.cmake) is a file, add_subdirectory(dir) is dir/CMakeLists.txt,
  -- both from the current list's directory; include(Name) is a module on
  -- CMAKE_MODULE_PATH, by convention cmake/. A module CMake itself ships
  -- (GNUInstallDirs) matches no file and stays unresolved.
  imports = {
    calls = { "include", "add_subdirectory" },
    resolvers = {
      { kind = "relative", suffixes = { ".cmake", "/CMakeLists.txt" } },
      { kind = "rooted", roots = { "", "cmake/" }, suffixes = { ".cmake" } },
    },
  },
}
