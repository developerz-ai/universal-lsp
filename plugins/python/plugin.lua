-- The official Python plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- Import resolution is native (analysis/src/resolve: relative dots, package
-- __init__.py, submodules bound by `from . import x`, src/ layout), so
-- `imports` declares the import forms only.
return {
  name = "python",
  version = "0.1.0",
  engine = ">=1.0",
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
      { token = "property", modifiers = { "getter" } },
      { token = "cached_property", modifiers = { "getter" } },
      { token = "override", modifiers = { "override" } }, -- of typing's `@override`
    },
    wrappers = { "decorated_definition" },
    -- pytest hands the fixtures of a conftest.py to every test below its directory.
    provider_files = { "conftest.py" },
    name_visibility = "underscore_is_private",
  },

  -- Celery runs the `run` of a task that is a class: `Resize().delay(1)`. One that is a function
  -- is named where it is sent (`resize.delay(1)`).
  runs = { { method = "run", calls = { "delay", "apply_async" }, common = true } },

  receivers = {
    constructors = { "__init__", "__new__", "__post_init__" },
    constructions = { "type_call" }, unseen_names = "module", callable_fields = true,
  },

  entrypoints = {
    files = { "__main__.py", "**/__main__.py", "manage.py", "main.py", "app.py", "wsgi.py", "asgi.py" },
    functions = { "main" },
    -- The standard library's, which leave the function to the code that names it. Any other
    -- may hand it to a framework: a command line's, a server's, a validator's.
    private_decorators = {
      "property", "staticmethod", "classmethod", "setter", "getter", "deleter",
      "abstractmethod", "abstractproperty", "override", "final", "overload", "wraps",
      "cache", "lru_cache", "cached_property", "total_ordering", "singledispatch",
      "singledispatchmethod", "contextmanager", "asynccontextmanager", "dataclass",
      "unique", "runtime_checkable", "no_type_check", "deprecated", "coroutine",
    },
    named = { files = { "**/examples/*.py" }, marks = { "__main__" } },
  },

  tests = {
    files = { "test_*.py", "*_test.py", "tests.py", "*_tests.py" },
    given = {
      { files = { "conftest.py" }, to = "below" },
      -- Django's tags and filters: a page calls one by its name, whoever imports the file.
      { files = { "**/templatetags/*.py" }, to = "all" },
    },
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

  -- Tier 3 (docs/plugins/authoring.md): annotated parameters, returns and
  -- assignments; a class called makes an instance; `self` is the instance.
  -- A name a block assigns belongs to the function (no `scope` rows for
  -- blocks); a name assigned two types is unknown.
  types = {
    style = "python",
    nullish = { "None" },
    -- `Self` may be a class that extends the one it stands in.
    opaque = { "Any", "object", "Self" },
    primitives = { "int", "float", "complex", "str", "bytes", "bool" },
    array_type = "list",
    promise_type = "Coroutine",
    wrappers = {
      { types = { "list", "List", "Sequence", "MutableSequence", "deque", "Deque" }, gives = { "[]", "for", "pop()", "popleft()" }, keeps = { "copy()" } },
      {
        types = {
          "Iterable", "Iterator", "Collection", "Generator", "AsyncIterable", "AsyncIterator", "AsyncGenerator",
          "set", "Set", "frozenset", "FrozenSet", "AbstractSet", "MutableSet",
        },
        gives = { "for", "pop()" },
      },
      {
        types = { "dict", "Dict", "Mapping", "MutableMapping", "defaultdict", "DefaultDict", "OrderedDict" },
        argument = 2,
        gives = { "[]", "get()", "pop()", "setdefault()" },
        keeps = { "copy()" },
        makes = { { type = "Iterable", by = { "values()" } } },
      },
      { types = { "Coroutine" }, argument = 3, gives = { "await" } },
      { types = { "Awaitable" }, gives = { "await" } },
      { types = { "Task", "Future" }, gives = { "await", "result()" } },
      -- `Annotated[Repo, Depends(repo)]`: a Repo.
      { types = { "Annotated", "Final", "ClassVar" }, through = true },
    },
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
      -- In an annotation: `int`, `None`, `list[int]`, `int | None`. A string there is read as the
      -- type its text is.
      { node = "type", role = "annotation", form = "wrapper" },
      { node = "identifier", role = "annotation", form = "named" },
      { node = "string", role = "annotation", form = "named" },
      -- `conf.Item`: a class of a module this file imports.
      { node = "attribute", role = "annotation", form = "named" },
      { node = "none", role = "annotation", form = "literal" },
      { node = "generic_type", role = "annotation", form = "generic" },
      { node = "union_type", role = "annotation", form = "union" },
      { node = "binary_operator", role = "annotation", form = "union", operators = { "|" } },
      -- `a.total() + 1`: what is in it is read; what it gives, any class may say (`__add__`).
      { node = "binary_operator", role = "operator" },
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
      { node = "subscript", role = "index", object = "value", alternatives = { "slice" } },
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
      {
        node = "boolean_operator",
        role = "operator",
        field = "operator",
        operators = { "or" },
        alternatives = { "left", "right" },
        present = "left",
      },
      {
        node = "boolean_operator",
        role = "operator",
        field = "operator",
        operators = { "and" },
        alternatives = { "left", "right" },
        absent = "left",
      },
      { node = "conditional_expression", role = "branch", alternatives = { "*", "else" } },
      { node = "return_statement", role = "return" },
      { node = "parenthesized_expression", role = "transparent" },
      { node = "await", role = "await" },
      -- Names a construct binds with no type known here: never an outer one.
      { node = "for_statement", role = "declares", name = "left", object = "right", assign = true },
      { node = "as_pattern", role = "declares", name = "alias", assign = true },
      { node = "augmented_assignment", role = "declares", name = "left", value = "right", assign = true },
      { node = "list_comprehension", role = "scope", names = "for_in_clause", name = "left" },
      { node = "set_comprehension", role = "scope", names = "for_in_clause", name = "left" },
      { node = "dictionary_comprehension", role = "scope", names = "for_in_clause", name = "left" },
      { node = "generator_expression", role = "scope", names = "for_in_clause", name = "left" },
    },
  },
}
