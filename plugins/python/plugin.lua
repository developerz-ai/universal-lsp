-- The official Python plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- Import resolution is native (analysis/src/resolve: relative dots, package
-- __init__.py, submodules bound by `from . import x`, src/ layout), so
-- `imports` declares the import forms only.
return {
  name = "python",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Python 3",

  languages = {
    {
      id = "python",
      extensions = { ".py", ".pyi", ".pyw" },
      filenames = { "SConstruct", "SConscript" },
      shebangs = { "python", "python2", "python3" },
      aliases = { "py", "python3" },
    },
  },

  grammar = { official = "python" },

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
      { token = "async", modifiers = { "async" } },
      { token = "staticmethod", modifiers = { "static" } },
      { token = "abstractmethod", modifiers = { "abstract" } },
    },
    wrappers = { "decorated_definition" },
    name_visibility = "underscore_is_private",
  },

  scopes = {
    scopes = {
      "module", "function_definition", "class_definition", "lambda", "list_comprehension",
      "dictionary_comprehension", "set_comprehension", "generator_expression",
    },
    definitions = {
      { node = "function_definition", kind = "function" },
      { node = "class_definition", kind = "class" },
    },
    references = { "identifier" },
  },

  imports = { calls = { "importlib.import_module", "__import__" }, nodes = { "import_statement", "import_from_statement" } },

  receivers = { constructions = { "type_call" }, unseen_names = "module" },

  -- pytest and unittest.
  test_markers = {
    files = { "**/test_*.py", "**/*_test.py", "tests/**/*.py", "test/**/*.py", "**/conftest.py" },
    function_prefixes = { "test" },
    annotations = { "pytest.mark.parametrize", "pytest.fixture" },
  },

  entrypoints = {
    files = { "__main__.py", "**/__main__.py", "manage.py", "main.py", "app.py", "wsgi.py", "asgi.py" },
    functions = { "main" },
  },

  frameworks = {
    -- @app.route("/x") / @bp.get("/x"); the decorated function is the handler.
    {
      name = "flask",
      routes = {
        { calls = { "app.route", "bp.route", "blueprint.route" } },
        { calls = { "app.get", "bp.get" }, method = "GET" },
        { calls = { "app.post", "bp.post" }, method = "POST" },
      },
    },
    {
      name = "fastapi",
      routes = {
        { calls = { "app.get", "router.get" }, method = "GET" },
        { calls = { "app.post", "router.post" }, method = "POST" },
        { calls = { "app.put", "router.put" }, method = "PUT" },
        { calls = { "app.patch", "router.patch" }, method = "PATCH" },
        { calls = { "app.delete", "router.delete" }, method = "DELETE" },
        { calls = { "app.api_route", "router.api_route", "app.websocket", "router.websocket" } },
      },
    },
    -- urls.py: path("users/<int:id>/", views.user_detail)
    { name = "django", detect = { "manage.py" }, routes = { { calls = { "path", "re_path" } } } },
  },

  completion = {
    keywords = {
      "False", "None", "True", "and", "as", "assert", "async", "await", "break", "class",
      "continue", "def", "del", "elif", "else", "except", "finally", "for", "from", "global",
      "if", "import", "in", "is", "lambda", "match", "case", "nonlocal", "not", "or", "pass",
      "raise", "return", "try", "while", "with", "yield", "self",
    },
    snippets = {
      { label = "def", body = "def ${1:name}(${2}):\n\t${0:pass}" },
      { label = "class", body = "class ${1:Name}:\n\tdef __init__(self${2}):\n\t\t${0:pass}" },
      { label = "main", body = "if __name__ == \"__main__\":\n\t${0:main()}" },
      { label = "test", body = "def test_${1:name}():\n\t${0:assert True}" },
    },
  },

  string_literals = {
    -- `os.environ["X"]` is a subscript, matched in facts.scm.
    { kind = "env_var", calls = { "os.getenv", "os.environ.get" } },
  },

  -- Tier 3 (docs/plugins/authoring.md): annotated parameters, returns and
  -- assignments; a class called makes an instance; `self` is the instance.
  -- A name a block assigns belongs to the function (no `scope` rows for
  -- blocks); a name assigned two types is unknown.
  types = {
    style = "python",
    nullish = { "None" },
    opaque = { "Any", "object" },
    primitives = { "int", "float", "complex", "str", "bytes", "bool" },
    array_type = "list",
    promise_type = "Coroutine",
    optional_type = "Optional",
    union_type = "Union",
    strict_arity = true,
    static_receivers = true,
    nodes = {
      { node = "integer", role = "literal", type = "complex", modifier = "j" },
      { node = "integer", role = "literal", type = "int" },
      { node = "float", role = "literal", type = "complex", modifier = "j" },
      { node = "float", role = "literal", type = "float" },
      { node = "string", role = "literal", type = "bytes", operators = { "b", "rb", "br" } },
      { node = "string", role = "literal", type = "str" },
      { node = "concatenated_string", role = "literal", type = "bytes", operators = { "b", "rb", "br" } },
      { node = "concatenated_string", role = "literal", type = "str" },
      { node = "true", role = "literal", type = "bool" },
      { node = "false", role = "literal", type = "bool" },
      { node = "none", role = "literal", type = "None" },
      { node = "identifier", role = "identifier" },
      -- In an annotation: `int`, `'Repo'`, `None`, `list[int]`, `int | None`.
      { node = "type", role = "annotation", form = "wrapper" },
      { node = "identifier", role = "annotation", form = "named" },
      { node = "string", role = "annotation", form = "named" },
      { node = "none", role = "annotation", form = "literal" },
      { node = "generic_type", role = "annotation", form = "generic" },
      { node = "union_type", role = "annotation", form = "union" },
      { node = "binary_operator", role = "annotation", form = "union", operators = { "|" } },
      { node = "assignment", role = "binding", name = "left", annotation = "type", value = "right", assign = true },
      { node = "named_expression", role = "binding", name = "name", value = "value", assign = true },
      { node = "typed_parameter", role = "parameter", annotation = "type" },
      { node = "typed_default_parameter", role = "parameter", name = "name", annotation = "type", value = "value" },
      { node = "default_parameter", role = "parameter", name = "name", value = "value" },
      {
        node = "function_definition",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "return_type",
        body = "body",
        type_parameters = "type_parameters",
        method = true,
      },
      { node = "lambda", role = "function", parameters = "parameters", body = "body" },
      { node = "class_definition", role = "class", name = "name", body = "body", extends = "argument_list" },
      { node = "attribute", role = "member", object = "object", property = "attribute" },
      { node = "call", role = "call", callee = "function", arguments = "arguments" },
      { node = "subscript", role = "index", object = "value" },
      { node = "list", role = "array" },
      -- `==` and `<` call methods a class may overload (NumPy returns an
      -- array): only identity and membership are always bool.
      {
        node = "comparison_operator",
        role = "operator",
        field = "operators",
        operators = { "is", "in" },
        type = "bool",
      },
      { node = "not_operator", role = "operator", type = "bool" },
      { node = "return_statement", role = "return" },
      { node = "parenthesized_expression", role = "transparent" },
      { node = "await", role = "await" },
      -- Names a construct binds with no type known here: never an outer one.
      { node = "for_statement", role = "declares", name = "left" },
      { node = "as_pattern", role = "declares", name = "alias" },
      { node = "list_comprehension", role = "scope", names = "for_in_clause", name = "left" },
      { node = "set_comprehension", role = "scope", names = "for_in_clause", name = "left" },
      { node = "dictionary_comprehension", role = "scope", names = "for_in_clause", name = "left" },
      { node = "generator_expression", role = "scope", names = "for_in_clause", name = "left" },
    },
  },
}
