-- The official C++ plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- `#include` resolution is native (analysis/src/resolve, with
-- compile_commands.json read as data), so `imports` declares the import forms
-- only. Templates are not instantiated: a dependent name stays unknown.
return {
  name = "cpp",
  version = "0.1.0",
  engine = ">=0.0",
  description = "C++ (C++98-C++23)",

  languages = {
    {
      id = "cpp",
      extensions = { ".cc", ".cpp", ".cxx", ".c++", ".hh", ".hpp", ".hxx", ".h++", ".ipp", ".inl" },
      -- A `.h` is C's (plugins/c) until it holds what no C file can. C allows
      -- `class x;`, `class x : public;` (a bit-field), `struct namespace {`,
      -- `template < n`, `template < typename * n`, `enum class x : 4;` and
      -- `asm(std :: "m"(x))`, so none of those is a marker.
      shared_extensions = { ".h" },
      content_markers = {
        "std :: *", "namespace * {", "namespace * ::", "using namespace *",
        "class * {", "class * * {", "class * : public *", "class * * : public *", "struct * : public *",
        "class * : public ::", "struct * : public ::",
        "class * : * {", "class * : * * {", "class * : * ::",
        "struct * : * {", "struct * : * * {", "struct * : * ::",
        -- Templated bases (`struct D : Base<T> {`) are C++ even without an
        -- access specifier. A C bit-field may contain `<`, so require the
        -- closing angle and the start of the class body as well.
        "class * : * < * > {", "struct * : * < * > {",
        "class * : * :: * < * > {", "struct * : * :: * < * > {",
        "class * : public * < * > {", "struct * : public * < * > {",
        "template < >", "template < typename *", "template < class *",
        "enum class * {", "enum class * : * {",
      },
      aliases = { "c++", "cxx" },
    },
  },

  grammar = { official = "cpp" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
    injections = "queries/injections.scm",
  },

  extraction = {
    qualifier = "::",
    keywords = {
      { token = "static", modifiers = { "static" } },
      { token = "virtual", modifiers = { "virtual" } },
      { token = "constexpr", modifiers = { "const" } },
      { token = "const", modifiers = { "const" } },
    },
  },

  scopes = {
    scopes = {
      "translation_unit", "namespace_definition", "class_specifier", "struct_specifier",
      "function_definition", "lambda_expression", "compound_statement", "for_statement",
      "for_range_loop",
    },
    definitions = {
      { node = "namespace_definition", kind = "namespace" },
      { node = "class_specifier", kind = "class" },
      { node = "struct_specifier", kind = "struct" },
      { node = "enum_specifier", kind = "enum" },
      { node = "enumerator", kind = "enum_member" },
      { node = "alias_declaration", kind = "type_alias" },
      { node = "concept_definition", kind = "interface" },
    },
    references = { "identifier", "type_identifier", "field_identifier", "namespace_identifier" },
  },

  imports = { nodes = { "preproc_include", "using_declaration" } },

  receivers = {
    member_access = { "arrow" },
    constructions = { "literal" },
    declarations = "type_name",
    implicit_self = true,
    members_only = true,
    unseen_names = "linker",
  },

  -- GoogleTest, Catch2, doctest.
  test_markers = {
    files = { "test/**", "tests/**", "**/*_test.cc", "**/*_test.cpp", "**/*_tests.cpp", "**/test_*.cpp" },
    calls = { "TEST", "TEST_F", "TEST_P", "TYPED_TEST", "TEST_CASE", "SCENARIO" },
  },

  entrypoints = { functions = { "main", "wmain", "WinMain" } },

  completion = {
    keywords = {
      "alignas", "alignof", "auto", "bool", "break", "case", "catch", "char", "class", "co_await",
      "co_return", "co_yield", "concept", "const", "consteval", "constexpr", "constinit",
      "const_cast", "continue", "decltype", "default", "delete", "do", "double", "dynamic_cast",
      "else", "enum", "explicit", "export", "extern", "false", "final", "float", "for", "friend",
      "goto", "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "nullptr",
      "operator", "override", "private", "protected", "public", "reinterpret_cast", "requires",
      "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct",
      "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid",
      "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "while",
    },
    snippets = {
      { label = "class", body = "class ${1:Name} {\npublic:\n\t$0\n};" },
      { label = "namespace", body = "namespace ${1:name} {\n\n$0\n\n} // namespace ${1:name}" },
      { label = "for range", body = "for (const auto& ${1:x} : ${2:xs}) {\n\t$0\n}" },
      { label = "TEST", body = "TEST(${1:Suite}, ${2:Name}) {\n\t$0\n}", detail = "GoogleTest case" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "getenv", "std::getenv", "secure_getenv" } },
  },
}
