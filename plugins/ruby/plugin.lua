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
}
