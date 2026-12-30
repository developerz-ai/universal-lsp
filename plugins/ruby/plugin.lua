-- The official Ruby plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- `require` resolution is the `imports` table. Zeitwerk's, which maps constants
-- and not import specs (`Shapes::Circle` -> app/*/shapes/circle.rb), is `autoload`.
return {
  name = "ruby",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Ruby 3 (Rails, RSpec, minitest)",

  languages = {
    {
      id = "ruby",
      extensions = { ".rb", ".rake", ".gemspec", ".ru" },
      filenames = { "Rakefile", "Gemfile", "Guardfile", "config.ru" },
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

  -- `private def area`, `attr_reader :side`: a call that is there for the definition in it.
  extraction = { qualifier = "::", setter_suffix = "=", wrappers = { "call" } },

  -- From the file's dir first, then the load path roots Bundler and Rails set up: require_relative
  -- from the first alone (queries/facts.scm, `@import.relative`). A `require` brings every top-level
  -- name in.
  imports = {
    wildcard = true,
    resolvers = {
      { kind = "relative", suffixes = { ".rb" } },
      { kind = "rooted", roots = { "lib", "app", "" }, suffixes = { ".rb" } },
    },
  },

  -- Zeitwerk, as Rails sets it up. `lib` is a root where a file of the application, or of an
  -- engine, says so (queries/facts.scm, `@literal.autoload_root`). Capitals are read off the
  -- definition: html_parser.rb that defines `HTMLParser` is that constant's, whatever
  -- `inflect.acronym` says, for Zeitwerk raises where the two disagree.
  autoload = {
    suffix = ".rb",
    application = "config/application.rb",
    parts = { "*.gemspec", "package.yml", "lib/*/engine.rb" },
    roots = { "app/*", "app/*/concerns" },
    load_path = { "lib", "app/*", "" },
  },

  -- Rails: `has_many :line_items` in a model is of a `LineItem`. The endings are Active
  -- Support's own for English, in its order: what an initializer adds to them is not seen,
  -- and a name it would change most likely leads to no class here.
  associations = {
    models = { "ActiveRecord::Base", "ApplicationRecord" },
    singular = {
      { many = "equipment", one = "equipment" }, { many = "information", one = "information" },
      { many = "rice", one = "rice" }, { many = "money", one = "money" },
      { many = "species", one = "species" }, { many = "series", one = "series" },
      { many = "fish", one = "fish" }, { many = "sheep", one = "sheep" },
      { many = "jeans", one = "jeans" }, { many = "police", one = "police" },
      { many = "zombies", one = "zombie" }, { many = "moves", one = "move" },
      { many = "sexes", one = "sex" }, { many = "children", one = "child" },
      { many = "men", one = "man" }, { many = "people", one = "person" },
      { many = "databases", one = "database" }, { many = "quizzes", one = "quiz" },
      { many = "matrices", one = "matrix" }, { many = "vertices", one = "vertex" },
      { many = "indices", one = "index" }, { many = "aliases", one = "alias" },
      { many = "alias", one = "alias" }, { many = "statuses", one = "status" },
      { many = "status", one = "status" }, { many = "octopi", one = "octopus" },
      { many = "octopus", one = "octopus" }, { many = "viri", one = "virus" },
      { many = "virus", one = "virus" }, { many = "crises", one = "crisis" },
      { many = "crisis", one = "crisis" }, { many = "shoes", one = "shoe" },
      { many = "oes", one = "o" }, { many = "buses", one = "bus" }, { many = "bus", one = "bus" },
      { many = "mice", one = "mouse" }, { many = "xes", one = "x" }, { many = "ches", one = "ch" },
      { many = "sses", one = "ss" }, { many = "shes", one = "sh" },
      { many = "movies", one = "movie" }, { many = "quies", one = "quy" },
      { many = "aies", one = "aie" }, { many = "eies", one = "eie" }, { many = "iies", one = "iie" },
      { many = "oies", one = "oie" }, { many = "uies", one = "uie" }, { many = "yies", one = "yie" },
      { many = "ies", one = "y" }, { many = "lves", one = "lf" }, { many = "rves", one = "rf" },
      { many = "tives", one = "tive" }, { many = "hives", one = "hive" },
      { many = "fves", one = "fve" }, { many = "ves", one = "fe" },
      { many = "analyses", one = "analysis" }, { many = "analysis", one = "analysis" },
      { many = "bases", one = "basis" }, { many = "basis", one = "basis" },
      { many = "diagnoses", one = "diagnosis" }, { many = "diagnosis", one = "diagnosis" },
      { many = "parentheses", one = "parenthesis" }, { many = "parenthesis", one = "parenthesis" },
      { many = "prognoses", one = "prognosis" }, { many = "prognosis", one = "prognosis" },
      { many = "synopses", one = "synopsis" }, { many = "synopsis", one = "synopsis" },
      { many = "theses", one = "thesis" }, { many = "thesis", one = "thesis" },
      { many = "ta", one = "tum" }, { many = "ia", one = "ium" }, { many = "news", one = "news" },
      { many = "ss", one = "ss" }, { many = "s", one = "" },
    },
  },

  -- Active Job and Sidekiq run a job's `perform`, whoever is told to: `SyncJob.perform_later(1)`,
  -- `SyncJob.set(wait: 5).perform_later(1)`, `ActiveJob.perform_all_later(SyncJob.new(1))`. Of
  -- `enqueue` (`SyncJob.new(1).enqueue`, Delayed Job) and `push_bulk` (sidekiq-bulk) others have
  -- one too.
  runs = {
    {
      method = "perform",
      calls = {
        "perform_later", "perform_now", "perform_async", "perform_in", "perform_at", "perform_bulk",
        "perform_sync", "perform_inline",
      },
      through = { "set" },
      given = { "perform_all_later" },
    },
    {
      method = "perform", calls = { "enqueue", "push_bulk" }, through = { "set" }, given = { "enqueue" },
      common = true,
    },
  },

  -- `UserMailer.with(user: user).welcome`: a mailer's action is a method of its instances.
  -- `Devise::Mailer` is one of a gem that applications build theirs on.
  actions = {
    bases = { "ActionMailer::Base", "ApplicationMailer", "Devise::Mailer" },
    through = { "with" },
  },

  receivers = {
    constructors = { "initialize" },
    instance_separator = "#", -- `Publish#call`; `Publish.call` is `def self.call`
    constructions = { "new_method" }, implicit_self = true, unseen_names = "workspace",
  },

  -- A constant names one class or module, whatever files open it. Two classes that each define
  -- `run`, or each have a base of their own, are two scripts' that never meet.
  reopened = {
    kinds = { "class", "module" },
    apart_by = { "method", "base" },
    package_files = { "Gemfile", "gems.rb", "*.gemspec" },
  },

  entrypoints = {
    files = { "bin/*", "exe/*", "config.ru", "Rakefile", "config/routes.rb", "app/controllers/**/*.rb", "app/jobs/**/*.rb" },
    named = { files = { "**/examples/*.rb" } },
  },

  tests = {
    files = { "*_test.rb", "*_spec.rb", "**/test/**/test_*.rb", "!test_helper.rb" },
    given = {
      {
        files = {
          "test_helper.rb", "spec_helper.rb", "rails_helper.rb", "**/test/helper.rb",
          "**/test/support/**", "**/spec/support/**", "**/test/factories/**",
          "**/spec/factories/**", "factories.rb", "**/test/fixtures/**", "**/spec/fixtures/**",
        },
        to = "suite",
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
