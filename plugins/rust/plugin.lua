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

  -- Tier 3: annotated `let`s, parameters, results and struct fields; struct
  -- expressions; methods and associated functions of the `impl`s in the
  -- file, `Self` and `self` included. A reference reads as what it refers to.
  -- Generic parameters are variables: the engine's `type_parameters` pass
  -- binds their names in a declaration's scope. Bounds, lifetimes and const
  -- parameters are not types: they have no annotation row, so they degrade
  -- to unknown rather than resolving to a nominal of the same spelling.
  -- Number literals (their type follows their use), `?`, macros, patterns,
  -- trait objects and a block's tail value stay unknown.
  types = {
    style = "typescript",
    nodes = {
      { node = "string_literal", role = "literal", type = "str" },
      { node = "raw_string_literal", role = "literal", type = "str" },
      { node = "boolean_literal", role = "literal", type = "bool" },
      { node = "char_literal", role = "literal", type = "char" },
      { node = "identifier", role = "identifier" },
      -- A type's name: the type in an annotation, the type itself in `Store { .. }`.
      { node = "type_identifier", role = "identifier" },
      { node = "type_identifier", role = "annotation", form = "named" },
      -- `T` in `<T: Trait>`: resolve it to the variable bound by the
      -- declaration, never to an unrelated nominal of the same spelling.
      { node = "type_parameter", role = "annotation", form = "named", name = "name" },
      { node = "primitive_type", role = "annotation", form = "primitive" },
      { node = "reference_type", role = "annotation", form = "wrapper", annotation = "type" },
      -- Lifetimes (elided, named and higher-ranked) and const generics may
      -- appear in `type_arguments` and `type_parameters`, but they are not
      -- types. No rows means unknown, not a same-named type.
      -- A trait bound is a constraint on a variable, not its type. Reading
      -- `dyn Trait` / `impl Trait` as `Trait` would claim a concrete type.
      { node = "generic_type", role = "annotation", form = "generic", name = "type", arguments = "type_arguments" },
      { node = "scoped_type_identifier", role = "annotation", form = "named", name = "name" },
      { node = "associated_type", role = "annotation", form = "named", name = "name" },
      { node = "let_declaration", role = "binding", name = "pattern", annotation = "type", value = "value" },
      { node = "parameter", role = "parameter", name = "pattern", annotation = "type" },
      -- `method`: the instance itself. A function of an `impl` without it
      -- is an associated function, read through the type (`Store::new`).
      { node = "self_parameter", role = "parameter", method = true },
      { node = "self", role = "self" },
      {
        node = "function_item",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        body = "body",
        type_parameters = "type_parameters",
      },
      {
        node = "function_signature_item",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        type_parameters = "type_parameters",
      },
      -- A lifetime parameter is not a type parameter: the engine's
      -- `type_parameters` pass reads every named child of the field, so
      -- `fn f<'a, T>` would bind `'a` as a type alongside `T`. It has no
      -- type row here: a lifetime use resolves to unknown, not to a type.
      -- The `type_parameter` annotation row above still gives `T` its
      -- variable inside bounded and unbounded generic declarations.
      -- Trait method signatures are functions too: their bodies see `self`
      -- and the trait's parameters.
      {
        node = "closure_expression",
        role = "function",
        parameters = "parameters",
        result = "return_type",
        body = "body",
      },
      { node = "block", role = "scope" },
      { node = "mod_item", role = "scope" },
      { node = "return_expression", role = "return" },
      -- A pattern's names have no type, and end where the pattern does: a
      -- loop's with its body, an arm's with its value, an `if let`'s with
      -- the `if`. What is matched is read before they exist.
      { node = "for_expression", role = "declares", name = "pattern", value = "value", body = "body" },
      { node = "let_condition", role = "declares", name = "pattern", value = "value" },
      { node = "match_arm", role = "declares", name = "pattern", body = "value" },
      -- `body`: an `if let`'s names end with the branch they matched for;
      -- `else` comes after it and reads the outer ones.
      { node = "if_expression", role = "scope", body = "consequence" },
      { node = "while_expression", role = "scope" },
      { node = "struct_item", role = "class", name = "name", body = "body", type_parameters = "type_parameters" },
      { node = "enum_item", role = "class", name = "name", type_parameters = "type_parameters" },
      { node = "trait_item", role = "class", name = "name", body = "body", type_parameters = "type_parameters" },
      -- `impl<T> Bx<T>` binds `T` for its methods; the impl's members stay
      -- members of the concrete type in the `type` field.
      {
        node = "impl_item",
        role = "class",
        name = "type",
        body = "body",
        type_parameters = "type_parameters",
      },
      { node = "field_declaration", role = "field", name = "name", annotation = "type" },
      { node = "field_expression", role = "member", object = "value", property = "field" },
      { node = "scoped_identifier", role = "member", object = "path", property = "name" },
      { node = "call_expression", role = "call", callee = "function", arguments = "arguments" },
      { node = "struct_expression", role = "construct", callee = "name", arguments = "body" },
      {
        node = "field_initializer_list",
        role = "record",
        field = "field_initializer",
        key = "field",
        value = "value",
        shorthand = "shorthand_field_initializer",
      },
      { node = "reference_expression", role = "transparent" },
      { node = "parenthesized_expression", role = "transparent" },
      { node = "type_cast_expression", role = "cast", annotation = "type", value = "value" },
      {
        node = "binary_expression",
        role = "operator",
        field = "operator",
        operators = { "==", "!=", "<", "<=", ">", ">=", "&&", "||" },
        type = "bool",
      },
    },
  },
}
