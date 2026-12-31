-- The official C++ plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- `#include` resolution is native (analysis/src/resolve, with
-- compile_commands.json read as data), so `imports` declares the import forms
-- only. Templates are not instantiated: a dependent name stays unknown.
return {
  name = "cpp",
  version = "0.1.0",
  engine = ">=1.0",
  description = "C++ (C++98-C++23)",

  languages = {
    {
      id = "cpp",
      extensions = { ".cc", ".cpp", ".cxx", ".c++", ".hh", ".hpp", ".hxx", ".h++", ".ipp", ".inl" },
      -- A `.h` is C's (plugins/c) until it holds what no C file can. C allows
      -- `class x;`, `class x : public;` (a bit-field), `struct namespace {`,
      -- `template < n`, `template < typename * n`, `enum class x : 4;`,
      -- `class x : N < M;` (a bit-field that compares) and `asm(std :: "m"(x))`,
      -- so none of those is a marker. No C struct has a `:` between its name and its `{`,
      -- whatever stands around the name (`struct API alignas(8) D final : private B<4> {`):
      -- what a conditional or a `case` has there is another statement's, or in brackets.
      -- Nor is a C type `const T&`, `const T<U>` or `const a::T`, or a function's head
      -- followed by `const`. `struct [[nodiscard]] X {` is C23.
      -- `virtual`, `mutable`, `friend`, `explicit` and `operator` are names in C, and may be a
      -- type's (`virtual f(int);`), but no such type is followed by another (`virtual int f();`).
      -- `delete` is a name too (`x = delete;`), and `override` and `noexcept` what a header
      -- defines to nothing for C: none of the three is a marker.
      shared_extensions = { ".h" },
      content_markers = {
        "std :: *", "namespace * {", "namespace * ::", "using namespace *",
        "class * {", "class * * {", "class * : public *", "class * * : public *", "struct * : public *",
        "class * : public ::", "struct * : public ::",
        "class * : * ::", "struct * : * ::",
        "class * ... : ... * {", "class * ... : ... > {",
        "struct * ... : ... * {", "struct * ... : ... > {",
        "template < >", "template < typename *", "template < class *",
        "enum class * {", "enum class * : * {",
        "const * &", "const * <", "const * :: *", "const {",
        "virtual ~", "virtual bool *", "virtual const char", "virtual struct", "virtual enum",
        "virtual * &", "virtual * <", "virtual * ::",
        "virtual void", "virtual char", "virtual short", "virtual int", "virtual long",
        "virtual float", "virtual double", "virtual unsigned", "virtual signed",
        "mutable bool *", "mutable struct",
        "mutable char", "mutable short", "mutable int", "mutable long", "mutable float",
        "mutable double", "mutable unsigned", "mutable signed",
        "friend bool *", "friend class * ;", "friend struct", "friend * &",
        "friend void", "friend char", "friend short", "friend int", "friend long", "friend float",
        "friend double", "friend unsigned", "friend signed",
        "default ;", "const =", "explicit operator bool",
        "bool operator = =", "bool operator ! =", "bool operator <",
        "struct * &",
        "char &", "short &", "int &", "long &", "float &", "double &", "unsigned &", "signed &",
        "struct * { * * ( ... ) const ;", "bool * ( ... ) const ;",
        "void * ( ... ) const ;", "char * ( ... ) const ;", "short * ( ... ) const ;",
        "int * ( ... ) const ;", "long * ( ... ) const ;", "float * ( ... ) const ;",
        "double * ( ... ) const ;", "unsigned * ( ... ) const ;", "signed * ( ... ) const ;",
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

  receivers = {
    constructors = { "@type" },
    member_access = { "arrow" },
    constructions = { "literal" },
    declarations = "type_name",
    implicit_self = true,
    members_only = true,
    unseen_names = "linker",
    family = "c",
    foreign_names = "global",
  },

  -- A namespace is open. A CMakeLists.txt below another is a directory of the same build.
  reopened = {
    kinds = { "module" },
    package_files = { "CMakeLists.txt", "meson.build", "conanfile.py", "vcpkg.json" },
    nested_packages = false,
  },

  entrypoints = { functions = { "main", "wmain", "WinMain" } },

  tests = {
    files = {
      "*_test.*", "*_tests.*", "*-test.*", "*-tests.*", "*_unittest.*", "test_*.*", "*Test.*",
      "*Tests.*", "*.test.*",
      "!*.h", "!*.hh", "!*.hpp", "!*.hxx", "!*.inl", "!*.ipp",
    },
  },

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
}
