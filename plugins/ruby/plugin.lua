-- The official Ruby plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- `require` resolution is the table below. Zeitwerk autoloading
-- (`Shapes::Circle` -> lib/shapes/circle.rb or app/*/shapes/circle.rb) is
-- native in analysis/src/resolve: it maps constants, not import specs.
return {
  name = "ruby",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Ruby 3 (Rails, RSpec, minitest)",

  languages = {
    {
      id = "ruby",
      extensions = { ".rb", ".rake", ".gemspec", ".ru" },
      filenames = { "Rakefile", "Gemfile", "Guardfile" },
      shebangs = { "ruby" },
      aliases = { "rb" },
    },
  },

  grammar = { official = "ruby" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
    injections = "queries/injections.scm",
  },

  extraction = { qualifier = "::", setter_suffix = "=" },

  scopes = {
    scopes = { "program", "class", "module", "method", "singleton_method", "block", "do_block", "lambda" },
    definitions = {
      { node = "class", kind = "class" },
      { node = "module", kind = "module" },
      { node = "method", kind = "method" },
      { node = "singleton_method", kind = "method" },
    },
    references = { "identifier", "constant" },
  },

  -- require_relative from the file's dir first, then the load path roots
  -- Bundler and Rails set up. A `require` brings every top-level name in.
  imports = {
    calls = { "require", "require_relative", "load" },
    wildcard = true,
    resolvers = {
      { kind = "relative", suffixes = { ".rb" } },
      { kind = "rooted", roots = { "lib", "app", "" }, suffixes = { ".rb" } },
    },
  },

  receivers = { constructions = { "new_method" }, implicit_self = true, unseen_names = "workspace" },

  test_markers = {
    files = { "spec/**/*_spec.rb", "test/**/*_test.rb", "test/**/test_*.rb" },
    calls = { "describe", "context", "it", "specify", "test" },
    function_prefixes = { "test_" },
  },

  entrypoints = {
    files = { "bin/*", "exe/*", "config.ru", "Rakefile", "config/routes.rb", "app/controllers/**/*.rb", "app/jobs/**/*.rb" },
  },

  frameworks = {
    -- config/routes.rb: get "/users/:id", to: "users#show"
    {
      name = "rails",
      detect = { "config.ru", "Gemfile" },
      routes = {
        { calls = { "get" }, method = "GET" },
        { calls = { "post" }, method = "POST" },
        { calls = { "put" }, method = "PUT" },
        { calls = { "patch" }, method = "PATCH" },
        { calls = { "delete" }, method = "DELETE" },
        { calls = { "match", "root" } },
      },
    },
  },

  completion = {
    keywords = {
      "BEGIN", "END", "alias", "and", "begin", "break", "case", "class", "def", "defined?", "do",
      "else", "elsif", "end", "ensure", "false", "for", "if", "in", "module", "next", "nil", "not",
      "or", "redo", "rescue", "retry", "return", "self", "super", "then", "true", "undef",
      "unless", "until", "when", "while", "yield", "require", "require_relative",
      "attr_reader", "attr_writer", "attr_accessor", "private", "protected", "public",
    },
    snippets = {
      { label = "def", body = "def ${1:name}${2}\n\t$0\nend" },
      { label = "class", body = "class ${1:Name}\n\t$0\nend" },
      { label = "module", body = "module ${1:Name}\n\t$0\nend" },
      { label = "describe", body = "describe ${1:Subject} do\n\t$0\nend" },
      { label = "it", body = "it \"${1:does something}\" do\n\t$0\nend" },
    },
  },

  string_literals = {
    -- `ENV["X"]` is an element reference, matched in facts.scm.
    { kind = "env_var", calls = { "ENV.fetch", "ENV.key?" } },
  },

  -- Tier 3. Ruby declares no types: a local, an instance variable and a
  -- method's result have one only when every value this file gives them has
  -- it, `nil` aside; a call on one that may be nil names no class (nil answers
  -- `to_s` and more), one through `&.` does. Known are instances (`Store.new`,
  -- `new` in a class method), what this class's methods and `attr_reader`s
  -- return, and, across files, what a method's last line or `return`s agree
  -- on. Unknown:
  -- parameters, block arguments, an `attr_accessor`'s variable, a module's
  -- `self`, literals' methods, anything a gem or a DSL decides.
  types = {
    style = "ruby",
    nullish = { "nil" },
    nested_types = "::",
    open_classes = true,
    agreeing_writes = true,
    self_calls = true,
    constructor = "new",
    class_factories = { "Struct.new", "Class.new", "Data.define", "Module.new" },
    visibility_calls = {
      "private", "protected", "public", "private_class_method", "public_class_method", "module_function",
    },
    ancestor_calls = { "include", "prepend" },
    attributes = {
      { call = "attr_reader", prefix = "@", reads = true },
      { call = "attr_writer", prefix = "@", writes = true },
      { call = "attr_accessor", prefix = "@", reads = true, writes = true },
      { call = "alias_method", prefix = "", writes = true },
      { call = "define_method", prefix = "", writes = true },
    },
    never = { "raise", "fail", "throw", "exit", "abort" },
    returns_receiver = { "tap", "freeze", "itself" },
    rebinds_self = { "instance_eval", "instance_exec", "class_eval", "class_exec", "module_eval", "module_exec" },
    implicit_parameters = { "_1", "_2", "_3", "_4", "_5", "_6", "_7", "_8", "_9", "it" },
    nodes = {
      { node = "integer", role = "literal", type = "Integer" },
      { node = "float", role = "literal", type = "Float" },
      { node = "string", role = "literal", type = "String" },
      { node = "simple_symbol", role = "literal", type = "Symbol" },
      { node = "true", role = "literal", type = "bool" },
      { node = "false", role = "literal", type = "bool" },
      { node = "nil", role = "literal", type = "nil" },
      { node = "identifier", role = "identifier" },
      { node = "constant", role = "identifier", constant = true },
      { node = "scope_resolution", role = "identifier", constant = true },
      { node = "instance_variable", role = "member" },
      { node = "self", role = "self" },
      -- `x&.m` (optional): sent to what `x` is besides nil.
      { node = "call", role = "call", object = "receiver", property = "method", arguments = "arguments",
        optional = true, operators = { "&." } },

      { node = "assignment", role = "binding", name = "left", value = "right", assign = true },
      {
        node = "operator_assignment",
        role = "binding",
        name = "left",
        value = "right",
        assign = true,
        field = "operator",
        operators = { "||=", "&&=" },
      },
      -- Names that are given something, not known what.
      { node = "left_assignment_list", role = "declares", assign = true },
      { node = "exception_variable", role = "declares", assign = true },
      { node = "for", role = "declares", name = "pattern", value = "value", assign = true },
      { node = "in_clause", role = "declares", name = "pattern", assign = true },
      { node = "match_pattern", role = "declares", name = "pattern", value = "value", assign = true },
      { node = "test_pattern", role = "declares", name = "pattern", value = "value", assign = true },

      { node = "class", role = "class", name = "name", body = "body", extends = "superclass", isolated = true },
      { node = "module", role = "class", name = "name", body = "body", isolated = true, mixin = true },
      { node = "alias", role = "field", name = "name" },
      { node = "singleton_class", role = "class", object = "value", body = "body" },
      { node = "method", role = "function", name = "name", body = "body", isolated = true },
      { node = "singleton_method", role = "function", object = "object", name = "name", body = "body", isolated = true },
      { node = "lambda", role = "function", body = "body" },
      { node = "keyword_pattern", role = "declares", name = "key", value = "value", assign = true },
      { node = "method_parameters", role = "declares", names = "identifier" },
      { node = "lambda_parameters", role = "declares", names = "identifier" },
      { node = "block_parameters", role = "declares", names = "identifier" },
      { node = "destructured_parameter", role = "declares", names = "identifier" },
      { node = "optional_parameter", role = "declares", name = "name", value = "value" },
      { node = "keyword_parameter", role = "declares", name = "name", value = "value" },
      { node = "splat_parameter", role = "declares", name = "name" },
      { node = "hash_splat_parameter", role = "declares", name = "name" },
      { node = "block_parameter", role = "declares", name = "name" },
      { node = "block", role = "scope" },
      { node = "do_block", role = "scope" },

      -- The value of a body is its last statement's.
      { node = "body_statement", role = "sequence", alternatives = { "rescue", "else" }, names = "ensure" },
      { node = "begin", role = "sequence", alternatives = { "rescue", "else" }, names = "ensure" },
      { node = "then", role = "sequence" },
      { node = "else", role = "sequence" },
      { node = "parenthesized_statements", role = "sequence" },
      -- `optional`: one with an alternative absent may give nil (an `if` with
      -- no `else`, an empty `when`); `x if c` never has its `else`.
      { node = "rescue", role = "branch", alternatives = { "body" }, optional = true },
      { node = "if", role = "branch", alternatives = { "consequence", "alternative" }, optional = true },
      { node = "unless", role = "branch", alternatives = { "consequence", "alternative" }, optional = true },
      { node = "elsif", role = "branch", alternatives = { "consequence", "alternative" }, optional = true },
      { node = "conditional", role = "branch", alternatives = { "consequence", "alternative" } },
      { node = "case", role = "branch", alternatives = { "when", "else" }, optional = true },
      { node = "when", role = "branch", alternatives = { "body" }, optional = true },
      { node = "if_modifier", role = "branch", alternatives = { "body", "else" }, optional = true },
      { node = "unless_modifier", role = "branch", alternatives = { "body", "else" }, optional = true },
      { node = "rescue_modifier", role = "branch", alternatives = { "body", "handler" } },
      {
        node = "binary",
        role = "operator",
        field = "operator",
        operators = { "||", "or" },
        alternatives = { "left", "right" },
        present = "left",
      },
      {
        node = "binary",
        role = "operator",
        field = "operator",
        operators = { "&&", "and" },
        alternatives = { "left", "right" },
        absent = "left",
      },
      { node = "return", role = "return", arguments = "argument_list" },
    },
  },
}
