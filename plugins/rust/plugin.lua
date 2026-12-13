-- The official Rust plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- `use`/`mod` resolution is native (analysis/src/resolve: crate roots,
-- mod.rs / foo.rs module files, workspace members from Cargo.toml), so
-- `imports` declares the import forms only. No injections: a macro's token
-- tree is not Rust items, and analysing it as such would invent definitions.
-- Macro expansion is out of reach; what a macro generates stays unknown.
return {
  name = "rust",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Rust 2021 (Axum, Actix, Tokio)",

  languages = {
    { id = "rust", extensions = { ".rs" }, aliases = { "rs" } },
  },

  grammar = { official = "rust" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = {
    qualifier = "::",
    keywords = {
      { token = "pub", visibility = "public" },
      { token = "crate", visibility = "internal" },
      { token = "async", modifiers = { "async" } },
      { token = "const", modifiers = { "const" } },
    },
  },

  scopes = {
    scopes = {
      "source_file", "mod_item", "impl_item", "trait_item", "function_item", "closure_expression",
      "block", "for_expression", "match_arm",
    },
    definitions = {
      { node = "function_item", kind = "function" },
      { node = "struct_item", kind = "struct" },
      { node = "enum_item", kind = "enum" },
      { node = "enum_variant", kind = "enum_member" },
      { node = "trait_item", kind = "trait" },
      { node = "mod_item", kind = "module" },
      { node = "type_item", kind = "type_alias" },
      { node = "const_item", kind = "constant" },
      { node = "static_item", kind = "variable" },
      { node = "field_declaration", kind = "field" },
    },
    references = { "identifier", "type_identifier", "field_identifier" },
  },

  imports = { nodes = { "use_declaration", "mod_item", "extern_crate_declaration" } },

  receivers = { constructions = { "literal", "new_method" }, unseen_names = "module" },

  test_markers = {
    files = { "tests/**/*.rs", "benches/**/*.rs" },
    annotations = { "test", "tokio::test", "rstest", "bench" },
  },

  entrypoints = {
    files = { "src/main.rs", "src/bin/*.rs", "build.rs", "examples/*.rs", "src/lib.rs" },
    functions = { "main" },
  },

  frameworks = {
    -- Router::new().route("/users/:id", get(show))
    { name = "axum", detect = { "Cargo.toml" }, routes = { { calls = { "route" } } } },
    -- #[get("/users/{id}")] on the handler fn; web::resource("/x").route(...)
    {
      name = "actix-web",
      detect = { "Cargo.toml" },
      routes = {
        { calls = { "get" }, method = "GET" },
        { calls = { "post" }, method = "POST" },
        { calls = { "put" }, method = "PUT" },
        { calls = { "patch" }, method = "PATCH" },
        { calls = { "delete" }, method = "DELETE" },
        { calls = { "web::resource", "web::scope" } },
      },
    },
  },

  completion = {
    keywords = {
      "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum",
      "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move",
      "mut", "pub", "ref", "return", "self", "Self", "static", "struct", "super", "trait", "true",
      "type", "unsafe", "use", "where", "while",
    },
    snippets = {
      { label = "fn", body = "fn ${1:name}(${2}) ${3:-> ${4:()} }{\n\t$0\n}" },
      { label = "impl", body = "impl ${1:Type} {\n\t$0\n}" },
      { label = "test", body = "#[test]\nfn ${1:name}() {\n\t$0\n}" },
      { label = "tests mod", body = "#[cfg(test)]\nmod tests {\n\tuse super::*;\n\n\t$0\n}" },
    },
  },

  string_literals = {
    -- `env!("X")` / `option_env!("X")` are macros, matched in facts.scm.
    { kind = "env_var", calls = { "std::env::var", "env::var", "std::env::var_os", "env::var_os" } },
  },
}
