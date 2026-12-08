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

  receivers = { constructions = { "type_call" } },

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
}
