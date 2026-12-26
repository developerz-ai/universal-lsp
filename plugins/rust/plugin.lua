-- The official Rust plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- `use`/`mod` resolution is native (analysis/src/resolve: crate roots,
-- mod.rs / foo.rs module files, workspace members from Cargo.toml), so
-- `imports` declares the import forms only. No injections: most of what a macro
-- is given is no Rust, and analysing it as such would invent definitions. A call
-- given nothing but items is found natively (analysis/src/extract/rust_given_items.hpp).
-- Macro expansion is out of reach; what a macro generates stays unknown.
return {
  name = "rust",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Rust 2021 (Axum, Actix, Tokio)",

  languages = {
    { id = "rust", extensions = { ".rs" }, filenames = { "build.rs" }, aliases = { "rs" } },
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
      { token = "super", visibility = "internal" }, -- `pub(super)`, `pub(in super::a)`
      { token = "self", visibility = "private" }, -- `pub(self)`
      { token = "async", modifiers = { "async" } },
      { token = "const", modifiers = { "const" } },
    },
  },

  receivers = { constructions = { "literal", "new_method" }, unseen_names = "module" },

  entrypoints = {
    files = { "src/main.rs", "src/bin/*.rs", "build.rs", "examples/*.rs", "src/lib.rs" },
    functions = { "main" },
    -- Not `no_mangle`, `test` or a macro's, which hand the function to a linker or a runner.
    private_decorators = {
      "derive", "allow", "warn", "deny", "forbid", "expect", "inline", "cold", "must_use",
      "deprecated", "doc", "cfg", "cfg_attr", "repr", "non_exhaustive", "track_caller",
      "target_feature", "automatically_derived", "skip", "path",
    },
    -- `cargo run --example show`, `cargo bench --bench show`
    named = {
      files = { "**/examples/*.rs", "**/examples/*/main.rs", "**/benches/*.rs", "**/benches/*/main.rs" },
    },
  },

  tests = {
    -- Cargo builds each file of `tests/` as a program of tests, with the modules below it.
    files = {
      "**/tests/**/*.rs", "*_test.rs", "*_tests.rs", "tests.rs",
      "!**/tests/common/**", "!**/tests/support/**", "!**/tests/**/mod.rs",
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

  -- Tier 3: annotated `let`s, parameters, results and struct fields; struct
  -- expressions; methods and associated functions of the `impl`s in the
  -- file, `Self` and `self` included. A reference reads as what it refers to,
  -- `dyn Port` and `impl Port` as the trait. `wrappers`: through what standard
  -- types a value is taken. Number literals (their type follows their use),
  -- macros, bounded generics and a block's tail value are unknown.
  types = {
    style = "rust",
    static_receivers = true,
    self_type = "Self",
    -- What calling an `async fn` gives, and `await` unwraps.
    promise_type = "Future",
    -- `x.clone()` of a type whose file writes no `clone` is another `x`.
    returns_receiver = { "clone", "to_owned" },
    wrappers = {
      {
        types = { "Option" },
        gives = {
          "unwrap()", "expect()", "unwrap_or()", "unwrap_or_default()", "unwrap_or_else()",
          "insert()", "get_or_insert()", "get_or_insert_with()", "?", "for",
          "Some",
        },
        keeps = {
          "as_ref()", "as_mut()", "as_deref()", "as_deref_mut()", "cloned()", "copied()", "clone()",
          "take()", "replace()", "filter()", "or()", "or_else()", "xor()", "inspect()",
        },
        makes = {
          { type = "Result", by = { "ok_or()", "ok_or_else()", "context()", "with_context()" } },
          { type = "Iterator", by = { "iter()", "iter_mut()", "into_iter()" } },
        },
        passes = { "map", "and_then", "is_some_and", "map_or:2", "map_or_else:2", "filter", "inspect", "is_none_or" },
      },
      {
        types = { "Result" },
        gives = {
          "unwrap()", "expect()", "unwrap_or()", "unwrap_or_default()", "unwrap_or_else()", "?",
          "for", "Ok",
        },
        keeps = {
          "as_ref()", "as_mut()", "as_deref()", "as_deref_mut()", "cloned()", "copied()", "clone()",
          "map_err()", "or_else()", "inspect()", "inspect_err()", "context()", "with_context()",
        },
        makes = { { type = "Option", by = { "ok()" } } },
        passes = { "map", "and_then", "is_ok_and", "map_or:2", "inspect" },
      },
      { types = { "Future", "BoxFuture", "LocalBoxFuture" }, gives = { "await" } },
      { types = { "JoinHandle" }, makes = { { type = "Result", by = { "await", "join()" } } } },
      -- `Vec` and what a slice, a set and their iterators share.
      {
        types = { "HashSet", "BTreeSet", "BinaryHeap", "VecDeque", "LinkedList" },
        gives = { "for" },
        keeps = { "clone()" },
        makes = {
          {
            type = "Option",
            by = {
              "first()", "last()", "get()", "take()", "pop()", "pop_first()", "pop_last()",
              "pop_front()", "pop_back()", "front()", "back()", "front_mut()", "back_mut()", "peek()",
            },
          },
          { type = "Iterator", by = { "iter()", "iter_mut()", "into_iter()", "drain()" } },
        },
        passes = { "retain" },
      },
      {
        types = { "Vec", "[]" },
        gives = { "[]", "for", "swap_remove()", "remove()" },
        keeps = {
          "clone()", "to_vec()", "as_slice()", "as_mut_slice()", "split_off()",
        },
        makes = {
          {
            type = "Option",
            by = {
              "first()", "last()", "first_mut()", "last_mut()", "get()", "get_mut()", "pop()",
            },
          },
          { type = "Iterator", by = { "iter()", "iter_mut()", "into_iter()", "drain()" } },
        },
        passes = { "retain", "retain_mut", "sort_by_key", "sort_unstable_by_key", "sort_by_cached_key" },
      },
      {
        types = { "Iterator", "IntoIterator", "DoubleEndedIterator", "ExactSizeIterator" },
        gives = { "for" },
        keeps = {
          "into_iter()", "by_ref()", "filter()", "rev()", "skip()", "take()", "step_by()",
          "skip_while()", "take_while()", "inspect()", "cloned()", "copied()", "fuse()", "cycle()",
          "peekable()", "chain()", "clone()",
        },
        makes = {
          {
            type = "Option",
            by = {
              "next()", "last()", "nth()", "find()", "max_by_key()", "min_by_key()", "max_by()",
              "min_by()", "max()", "min()", "next_back()", "peek()", "reduce()", "nth_back()",
            },
          },
          { type = "#pairs", by = { "enumerate()" } },
        },
        passes = {
          "map", "for_each", "filter", "filter_map", "flat_map", "find", "any", "all", "position",
          "max_by_key", "min_by_key", "skip_while", "take_while", "map_while", "inspect",
          "partition", "find_map", "try_for_each",
        },
      },
      -- Behind a `#`: no type that code spells, but a stage of this table. What gives `(i, row)`
      -- by turns, and one such pair: `Enumerate<I>` itself is about an iterator, not its items.
      {
        types = { "#pairs" },
        keeps = { "rev()", "skip()", "take()", "filter()", "skip_while()", "take_while()", "step_by()" },
        makes = { { type = "#pair", by = { "for" } } },
      },
      { types = { "#pair" }, gives = { ".1", "1" } },
      {
        types = { "HashMap", "BTreeMap" },
        argument = 2,
        gives = { "[]" },
        keeps = { "clone()" },
        makes = {
          { type = "Option", by = { "get()", "get_mut()", "remove()", "insert()" } },
          { type = "Iterator", by = { "values()", "values_mut()", "into_values()" } },
          { type = "#pairs", by = { "iter()", "iter_mut()", "into_iter()", "drain()" } },
          { type = "#pair", by = { "for" } },
        },
      },
      -- What reads as what it points to.
      {
        types = { "Arc", "Rc", "Box", "Cow", "ManuallyDrop", "LazyLock", "LazyCell", "Lazy", "Pin" },
        through = true,
        gives = { "as_ref()", "as_mut()", "deref()", "deref_mut()", "into_owned()" },
        keeps = { "clone()" },
        wraps = { "new", "clone" },
      },
      -- The `Option<Arc<Row>>` that `upgrade()` gives: a `clone()` of what is in it is the `Arc`'s.
      { types = { "Weak" }, keeps = { "clone()" }, makes = { { type = "#upgraded", by = { "upgrade()" } } } },
      { types = { "#upgraded" }, makes = { { type = "Arc", by = { "unwrap()", "expect()", "?", "Some" } } } },
      -- A lock hands on a guard, by `lock().unwrap()`, `lock().await` or `lock()`.
      {
        types = { "Mutex", "RwLock" },
        makes = {
          {
            type = "MutexGuard",
            by = {
              "lock()", "try_lock()", "blocking_lock()", "read()", "write()", "lock_owned()",
              "read_owned()", "write_owned()",
            },
          },
        },
        wraps = { "new" },
      },
      {
        types = { "MutexGuard", "RwLockReadGuard", "RwLockWriteGuard", "Ref", "RefMut" },
        through = true,
        keeps = { "unwrap()", "expect()", "await", "?", "Ok", "Some" },
      },
      {
        types = { "RefCell" },
        makes = { { type = "Ref", by = { "borrow()", "borrow_mut()" } } },
        wraps = { "new" },
      },
      {
        types = { "OnceLock", "OnceCell" },
        gives = { "get_or_init()" },
        makes = { { type = "Option", by = { "get()", "get_mut()" } } },
      },
      -- Extractors of Axum: `State(repo): State<Repo>`. Bevy has a `Query` too, with methods.
      {
        types = { "State", "Json", "Extension", "Form" },
        through = true,
        gives = { "State", "Json", "Extension", "Form", "0" },
        keeps = { "clone()" },
      },
      { types = { "Path" }, through = true, gives = { "Path", "0" } }, -- it has no `clone` of its own
      { types = { "Query" }, gives = { "Query", "0" } },
    },
    nodes = {
      { node = "string_literal", role = "literal", type = "str" },
      { node = "raw_string_literal", role = "literal", type = "str" },
      { node = "boolean_literal", role = "literal", type = "bool" },
      { node = "char_literal", role = "literal", type = "char" },
      { node = "identifier", role = "identifier" },
      -- A type's name: the type in an annotation, the type itself in `Store { .. }`.
      { node = "type_identifier", role = "identifier" },
      { node = "type_identifier", role = "annotation", form = "named" },
      { node = "primitive_type", role = "annotation", form = "primitive" },
      { node = "reference_type", role = "annotation", form = "wrapper", annotation = "type" },
      { node = "generic_type", role = "annotation", form = "generic", name = "type", arguments = "type_arguments" },
      { node = "scoped_type_identifier", role = "annotation", form = "named" },
      { node = "lifetime", role = "annotation", form = "none" },
      { node = "lifetime_parameter", role = "annotation", form = "none" },
      { node = "slice_type", role = "annotation", form = "generic", type = "[]" },
      { node = "array_type", role = "annotation", form = "generic", type = "[]" },
      -- `dyn Port + Send`: beside one trait stand only the likes of `Send`.
      { node = "bounded_type", role = "annotation", form = "wrapper" },
      { node = "dynamic_type", role = "annotation", form = "wrapper", annotation = "trait" },
      { node = "abstract_type", role = "annotation", form = "wrapper", annotation = "trait" },
      -- `impl Iterator<Item = Row>`: what an associated type is set to.
      { node = "type_binding", role = "annotation", form = "wrapper", annotation = "type" },
      -- `alternative`: a `let .. else`'s, where the pattern's names are not.
      {
        node = "let_declaration",
        role = "binding",
        name = "pattern",
        annotation = "type",
        value = "value",
        alternatives = { "alternative" },
      },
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
      -- A pattern's names have what it takes of the value (`Some(row)` of an
      -- `Option<Row>`), and end where the pattern does: a loop's with its body,
      -- an arm's with its value, an `if let`'s with the `if`. What is matched
      -- is read before they exist.
      { node = "tuple_struct_pattern", role = "pattern", callee = "type" },
      { node = "tuple_pattern", role = "pattern" },
      { node = "ref_pattern", role = "transparent" },
      { node = "mut_pattern", role = "transparent", value = "identifier" },
      { node = "reference_pattern", role = "transparent" },
      { node = "match_pattern", role = "transparent" },
      { node = "match_expression", role = "switch", value = "value" },
      { node = "for_expression", role = "declares", name = "pattern", object = "value", body = "body" },
      { node = "let_condition", role = "declares", name = "pattern", value = "value" },
      { node = "match_arm", role = "declares", name = "pattern", body = "value" },
      -- `body`: an `if let`'s names end with the branch they matched for;
      -- `else` comes after it and reads the outer ones.
      { node = "if_expression", role = "scope", body = "consequence" },
      { node = "while_expression", role = "scope" },
      { node = "struct_item", role = "class", name = "name", body = "body", type_parameters = "type_parameters" },
      { node = "enum_item", role = "class", name = "name", type_parameters = "type_parameters" },
      { node = "type_item", role = "class", name = "name", body = "type", type_parameters = "type_parameters" },
      -- `mixin`: `Self` in it is whoever implements it.
      { node = "trait_item", role = "class", name = "name", body = "body", type_parameters = "type_parameters", mixin = true },
      {
        node = "impl_item",
        role = "class",
        name = "type",
        body = "body",
        type_parameters = "type_parameters",
        assign = true,
      },
      { node = "field_declaration", role = "field", name = "name", annotation = "type" },
      { node = "field_expression", role = "member", object = "value", property = "field" },
      { node = "scoped_identifier", role = "member", object = "path", property = "name", constant = true },
      { node = "generic_function", role = "transparent", value = "function" },
      { node = "macro_invocation", role = "tokens", callee = "macro", arguments = "token_tree" },
      { node = "await_expression", role = "await" },
      { node = "try_expression", role = "unwrap", type = "?" },
      { node = "index_expression", role = "index", object = "*", alternatives = { "range_expression" } },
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
