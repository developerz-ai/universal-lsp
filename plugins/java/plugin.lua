-- The official Java plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
--
-- Import resolution is native (analysis/src/resolve: the package path under
-- src/main/java, src/test/java or the root), so `imports` declares the import
-- form only.
return {
  name = "java",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Java 21 (JUnit, Spring)",

  languages = {
    { id = "java", extensions = { ".java" } },
  },

  grammar = { official = "java" },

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
      { token = "public", visibility = "public" },
      { token = "protected", visibility = "protected" },
      { token = "private", visibility = "private" },
      { token = "static", modifiers = { "static" } },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "final", modifiers = { "final" } },
      { token = "Override", modifiers = { "override" } }, -- of `@Override`
    },
  },

  receivers = {
    constructors = { "@type" },
    contracts = {
      { of = "Object", members = { "toString()" } },
      { of = "Object", members = { "equals(Object)" } },
      { of = "Object", members = { "hashCode()" } },
      { of = "Object", members = { "clone()" } },
      { of = "Object", members = { "finalize()" } },
    },
    declarations = "type_name", implicit_self = true, directory_package = true, unseen_names = "package",
    family = "jvm",
  },

  entrypoints = {
    functions = { "main" },
    private_decorators = {
      "Override", "Deprecated", "SuppressWarnings", "SafeVarargs", "FunctionalInterface",
    },
  },

  tests = { files = { "*Test.java", "*Tests.java", "Test*.java", "*TestCase.java", "*IT.java" } },

  completion = {
    keywords = {
      "abstract", "assert", "boolean", "break", "byte", "case", "catch", "char", "class", "const",
      "continue", "default", "do", "double", "else", "enum", "extends", "final", "finally",
      "float", "for", "if", "implements", "import", "instanceof", "int", "interface", "long",
      "native", "new", "package", "permits", "private", "protected", "public", "record",
      "return", "sealed", "short", "static", "strictfp", "super", "switch", "synchronized",
      "this", "throw", "throws", "transient", "try", "var", "void", "volatile", "while",
      "yield", "true", "false", "null",
    },
    snippets = {
      { label = "class", body = "public class ${1:Name} {\n\t$0\n}" },
      { label = "main", body = "public static void main(String[] args) {\n\t$0\n}" },
      { label = "test", body = "@Test\nvoid ${1:name}() {\n\t$0\n}" },
    },
  },

  -- Tier 3: the declared types of locals, fields, parameters and results;
  -- `var` from its value; `new`; members through `this` and, for a field
  -- this class declares, without it; static members through the class.
  -- Overloads, inherited or interface members from another file, anonymous
  -- classes, wildcards and bounded type parameters are unknown.
  types = {
    style = "java",
    opaque = { "var" },
    primitives = { "String" },
    array_type = "[]",
    wrappers = {
      {
        types = { "Optional" },
        gives = { "get()", "orElse()", "orElseThrow()", "orElseGet()" },
        keeps = { "filter()", "or()" },
        makes = { { type = "Stream", by = { "stream()" } } },
        passes = { "ifPresent", "ifPresentOrElse", "map", "flatMap", "filter" },
      },
      {
        types = {
          "Collection", "Iterable", "List", "ArrayList", "LinkedList", "Vector", "Stack", "Set", "HashSet",
          "LinkedHashSet", "TreeSet", "SortedSet", "NavigableSet", "Queue", "Deque", "ArrayDeque",
          "PriorityQueue", "BlockingQueue", "CopyOnWriteArrayList",
        },
        gives = {
          "for", "get()", "getFirst()", "getLast()", "first()", "last()", "peek()", "peekFirst()", "peekLast()",
          "poll()", "pollFirst()", "pollLast()", "pop()", "element()", "removeFirst()", "removeLast()", "take()",
        },
        keeps = { "subList()", "reversed()" },
        makes = {
          { type = "Stream", by = { "stream()", "parallelStream()" } },
          { type = "Iterator", by = { "iterator()", "listIterator()", "descendingIterator()" } },
        },
        passes = { "forEach", "removeIf" },
      },
      {
        types = { "Stream" },
        keeps = {
          "filter()", "sorted()", "distinct()", "limit()", "skip()", "peek()", "takeWhile()", "dropWhile()",
          "parallel()", "sequential()", "onClose()", "unordered()",
        },
        makes = {
          { type = "Optional", by = { "findFirst()", "findAny()", "max()", "min()" } },
          { type = "List", by = { "toList()" } },
          { type = "Iterator", by = { "iterator()" } },
        },
        passes = {
          "map", "filter", "flatMap", "forEach", "forEachOrdered", "anyMatch", "allMatch", "noneMatch",
          "peek", "mapToInt", "mapToLong", "mapToDouble", "takeWhile", "dropWhile",
        },
      },
      { types = { "Iterator", "ListIterator" }, gives = { "next()", "previous()" } },
      {
        types = {
          "Map", "HashMap", "LinkedHashMap", "TreeMap", "SortedMap", "NavigableMap", "ConcurrentMap",
          "ConcurrentHashMap", "EnumMap",
        },
        argument = 2,
        gives = { "get()", "getOrDefault()", "computeIfAbsent()", "putIfAbsent()", "put()" },
        makes = { { type = "Collection", by = { "values()" } } },
      },
      {
        types = { "Future", "CompletableFuture", "CompletionStage" },
        gives = { "get()", "join()", "getNow()" },
        passes = { "thenApply", "thenAccept", "thenCompose", "thenApplyAsync", "thenAcceptAsync" },
      },
      { types = { "Supplier", "AtomicReference", "ThreadLocal", "WeakReference", "SoftReference" }, gives = { "get()" } },
      { types = { "Callable" }, gives = { "call()" } },
    },
    static_receivers = true,
    nodes = {
      { node = "decimal_integer_literal", role = "literal", type = "long", modifier = "l" },
      { node = "decimal_integer_literal", role = "literal", type = "int" },
      { node = "decimal_floating_point_literal", role = "literal", type = "float", modifier = "f" },
      { node = "decimal_floating_point_literal", role = "literal", type = "double" },
      { node = "string_literal", role = "literal", type = "String" },
      { node = "character_literal", role = "literal", type = "char" },
      { node = "true", role = "literal", type = "boolean" },
      { node = "false", role = "literal", type = "boolean" },
      { node = "identifier", role = "identifier" },
      -- A class's name: the type in an annotation, the class in `new Store()`.
      { node = "type_identifier", role = "identifier" },
      { node = "type_identifier", role = "annotation", form = "named" },
      { node = "scoped_type_identifier", role = "annotation", form = "named" },
      { node = "integral_type", role = "annotation", form = "primitive" },
      { node = "floating_point_type", role = "annotation", form = "primitive" },
      { node = "boolean_type", role = "annotation", form = "primitive" },
      { node = "void_type", role = "annotation", form = "primitive" },
      { node = "generic_type", role = "annotation", form = "generic" },
      { node = "array_type", role = "annotation", form = "array", arguments = "dimensions" },
      -- `Store a = x, b;`: the type is the declaration's, each name a declarator.
      { node = "local_variable_declaration", role = "binding", names = "variable_declarator", annotation = "type" },
      {
        node = "field_declaration",
        role = "binding",
        names = "variable_declarator",
        annotation = "type",
        modifier = "static",
      },
      -- An interface's own, which hides a field of the class around it.
      { node = "constant_declaration", role = "binding", names = "variable_declarator", annotation = "type" },
      { node = "variable_declarator", role = "binding", name = "name", value = "value" },
      { node = "formal_parameter", role = "parameter", name = "name", annotation = "type" },
      -- The iterable (`object`) is read first; the loop variable has its
      -- declared type in the `body`, and ends with it.
      {
        node = "enhanced_for_statement",
        role = "declares",
        name = "name",
        annotation = "type",
        object = "value",
        body = "body",
      },
      -- A pattern variable lives where its match is proven: flow the rows
      -- cannot follow, so no type. A resource has its declared type.
      { node = "instanceof_expression", role = "declares", name = "name" },
      { node = "type_pattern", role = "declares", names = "identifier" },
      { node = "record_pattern_component", role = "declares", names = "identifier" },
      { node = "resource", role = "declares", name = "name", annotation = "type", value = "value" },
      { node = "catch_formal_parameter", role = "declares", name = "name" },
      { node = "catch_clause", role = "scope" },
      -- The resources and the body: `catch` and `finally` come after `body`
      -- and never see a resource.
      { node = "try_with_resources_statement", role = "scope", body = "body" },
      {
        node = "method_declaration",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "type",
        body = "body",
        type_parameters = "type_parameters",
        modifier = "static",
      },
      {
        node = "constructor_declaration",
        role = "function",
        name = "name",
        parameters = "parameters",
        body = "body",
        type_parameters = "type_parameters",
      },
      { node = "lambda_expression", role = "function", parameters = "parameters", body = "body" },
      { node = "block", role = "scope" },
      { node = "constructor_body", role = "scope" },
      { node = "for_statement", role = "scope" },
      { node = "return_statement", role = "return" },
      {
        node = "class_declaration",
        role = "class",
        name = "name",
        body = "body",
        extends = "superclass",
        type_parameters = "type_parameters",
      },
      {
        node = "interface_declaration",
        role = "class",
        name = "name",
        body = "body",
        extends = "extends_interfaces",
        type_parameters = "type_parameters",
      },
      { node = "enum_declaration", role = "class", name = "name", body = "body" },
      -- `record Line(Point start)`: `start()` gives a Point, which other files ask the definition
      -- for. `names`: what no component has, so none is a member here, where one of the name is
      -- the field or the method and not both.
      {
        node = "record_declaration",
        role = "class",
        name = "name",
        parameters = "parameters",
        names = "compact_constructor_declaration",
        body = "body",
      },
      { node = "this", role = "self" },
      { node = "field_access", role = "member", object = "object", property = "field" },
      -- `till::open`, `make()::open`: the name behind the `::`.
      { node = "method_reference", role = "member", object = "*", property = "::" },
      -- `a.b(x)` is one node: `object` the receiver, `property` the method.
      { node = "method_invocation", role = "call", object = "object", property = "name", arguments = "arguments" },
      { node = "object_creation_expression", role = "construct", callee = "type", arguments = "arguments" },
      { node = "cast_expression", role = "cast", annotation = "type", value = "value" },
      { node = "parenthesized_expression", role = "transparent" },
      -- `case RED:` over a selector typed as an enum is that enum's RED.
      { node = "switch_expression", role = "switch", value = "condition", names = "switch_label" },
      { node = "switch_statement", role = "switch", value = "condition", names = "switch_label" },
      { node = "array_access", role = "index", object = "array" },
      {
        node = "binary_expression",
        role = "operator",
        field = "operator",
        operators = { "==", "!=", "<", "<=", ">", ">=", "&&", "||" },
        type = "boolean",
      },
    },
  },
}
