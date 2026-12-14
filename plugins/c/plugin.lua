-- The official C plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- `#include` resolution is native (analysis/src/resolve: include dirs from
-- compile_commands.json and the conventional include/ and src/), so `imports`
-- declares the import form only. `.h` is C unless its text holds a C++
-- construct (plugins/cpp: `content_markers`); `[languages]` in ulsp.toml overrides both.
return {
  name = "c",
  version = "0.1.0",
  engine = ">=0.0",
  description = "C (C89-C23)",

  languages = {
    { id = "c", extensions = { ".c", ".h" }, shebangs = { "tcc" } },
  },

  grammar = { official = "c" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = {
    keywords = {
      { token = "static", modifiers = { "static" } },
      { token = "const", modifiers = { "const" } },
    },
  },

  -- Bindings whose name field is a plain identifier; a function's name sits
  -- inside nested declarators, which locals.scm and tags.scm handle.
  scopes = {
    scopes = { "translation_unit", "function_definition", "compound_statement", "for_statement" },
    definitions = {
      { node = "struct_specifier", kind = "struct" },
      { node = "union_specifier", kind = "struct" },
      { node = "enum_specifier", kind = "enum" },
      { node = "enumerator", kind = "enum_member" },
    },
    references = { "identifier", "type_identifier", "field_identifier" },
  },

  imports = { nodes = { "preproc_include" } },

  receivers = {
    member_access = { "arrow" }, declarations = "type_name", members_only = true, unseen_names = "linker",
  },

  -- Unity / cmocka / Criterion conventions.
  test_markers = {
    files = { "test/**/*.c", "tests/**/*.c", "**/test_*.c", "**/*_test.c" },
    function_prefixes = { "test_" },
  },

  entrypoints = { functions = { "main" } },

  completion = {
    keywords = {
      "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else",
      "enum", "extern", "float", "for", "goto", "if", "inline", "int", "long", "register",
      "restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch", "typedef",
      "union", "unsigned", "void", "volatile", "while", "_Bool", "_Static_assert", "bool",
      "true", "false", "nullptr", "NULL",
    },
    snippets = {
      { label = "main", body = "int main(int argc, char **argv) {\n\t$0\n\treturn 0;\n}" },
      { label = "for", body = "for (size_t ${1:i} = 0; ${1:i} < ${2:n}; ++${1:i}) {\n\t$0\n}" },
      { label = "struct", body = "struct ${1:name} {\n\t$0\n};" },
      { label = "include guard", body = "#ifndef ${1:NAME}_H\n#define ${1:NAME}_H\n\n$0\n\n#endif" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "getenv", "secure_getenv" } },
  },
}
