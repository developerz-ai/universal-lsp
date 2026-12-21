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

  -- Tier 3. The declared types of locals, globals, parameters, struct fields
  -- and results, through nested declarators (`*p`, `p[3]`, `(*f)(int)`) and
  -- typedefs; members through `.` and `->`. A pointer reads as what it points
  -- to. Unknown: literals and casts (C converts between them), what is passed
  -- to a function pointer, an anonymous struct, a typedef of a function or an
  -- array, and a name a preprocessor conditional declares (which branch holds
  -- is the build's).
  types = {
    style = "c",
    array_type = "[]",
    open_classes = true,
    nodes = {
      { node = "identifier", role = "identifier" },
      { node = "primitive_type", role = "annotation", form = "primitive" },
      { node = "sized_type_specifier", role = "annotation", form = "primitive" },
      { node = "type_identifier", role = "annotation", form = "named" },
      { node = "struct_specifier", role = "annotation", form = "wrapper", annotation = "name" },
      { node = "union_specifier", role = "annotation", form = "wrapper", annotation = "name" },

      -- `Store *a = x, b[3];`: one type, each declarator making its own of it.
      { node = "declaration", role = "binding", name = "declarator", annotation = "type" },
      { node = "init_declarator", role = "declarator", name = "declarator", value = "value" },
      { node = "pointer_declarator", role = "declarator", name = "declarator" },
      { node = "parenthesized_declarator", role = "declarator", name = "*" },
      { node = "attributed_declarator", role = "declarator", name = "*" },
      { node = "array_declarator", role = "declarator", name = "declarator", form = "array" },
      { node = "function_declarator", role = "declarator", name = "declarator", parameters = "parameters" },
      { node = "parameter_declaration", role = "parameter", name = "declarator", annotation = "type" },
      { node = "assignment_expression", role = "binding", name = "left", value = "right", assign = true },
      -- Which branch the build takes is not known: what any declares is
      -- unknown, `#ifdef FEATURE` alone too. An include guard is read: one
      -- `#ifndef` branch whose first child defines the `name` it tests.
      { node = "preproc_if", role = "declares", names = "declaration", alternatives = { "alternative" } },
      { node = "preproc_ifdef", role = "declares", name = "name", names = "declaration", alternatives = { "alternative" }, operators = { "#ifndef" } },
      { node = "preproc_elif", role = "declares", names = "declaration" },
      { node = "preproc_elifdef", role = "declares", names = "declaration" },
      { node = "preproc_else", role = "declares", names = "declaration" },

      {
        node = "function_definition",
        role = "function",
        name = "declarator",
        parameters = "declarator",
        result = "type",
        body = "body",
      },
      { node = "compound_statement", role = "scope" },
      { node = "for_statement", role = "scope" },
      { node = "return_statement", role = "return" },

      -- `typedef struct S { ... } T;`: T is S, and S is declared too.
      { node = "type_definition", role = "class", name = "declarator", body = "type" },
      { node = "struct_specifier", role = "class", name = "name", body = "body" },
      { node = "union_specifier", role = "class", name = "name", body = "body" },
      { node = "field_declaration", role = "field", name = "declarator", annotation = "type" },

      -- `a.b` and `a->b` alike.
      { node = "field_expression", role = "member", object = "argument", property = "field" },
      { node = "call_expression", role = "call", callee = "function", arguments = "arguments" },
      { node = "subscript_expression", role = "index", object = "argument" },
      { node = "pointer_expression", role = "transparent", value = "argument", field = "operator", operators = { "*", "&" } },
      { node = "parenthesized_expression", role = "transparent" },
      { node = "conditional_expression", role = "branch", alternatives = { "consequence", "alternative" } },
    },
  },
}
