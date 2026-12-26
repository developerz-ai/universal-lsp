-- The official Kotlin plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- queries/tags.scm is authored here: fwcd/tree-sitter-kotlin ships none.
--
-- Import resolution is native and shared with Java (analysis/src/resolve: the
-- package path, `.kt` or `.java`), so `imports` declares the import form only.
return {
  name = "kotlin",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Kotlin (JUnit, Spring, Ktor)",

  languages = {
    { id = "kotlin", extensions = { ".kt", ".kts" }, aliases = { "kt" } },
  },

  grammar = { official = "kotlin" },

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
      { token = "internal", visibility = "internal" },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "override", modifiers = { "override" } },
      { token = "suspend", modifiers = { "async" } },
      { token = "const", modifiers = { "const" } },
      { token = "val", modifiers = { "readonly" } },
      { token = "expect", modifiers = { "partial", "abstract" } },
      { token = "actual", modifiers = { "partial" } },
    },
  },

  -- `val c = Circle(2.0)` constructs: Kotlin has no `new`.
  receivers = {
    constructors = { "constructor" },
    constructions = { "type_call" }, implicit_self = true, directory_package = true, unseen_names = "package",
    -- One package holds both a Java file's classes and these: each is seen as the class file
    -- it becomes.
    family = "jvm",
    elsewhere = {
      file_class = "Kt",
      accessors = true,
      instances = { "INSTANCE", "Companion" },
      types = {
        { name = "Any", names = { "Object" } },
        { name = "Boolean", names = { "boolean", "Boolean" } },
        { name = "Byte", names = { "byte", "Byte" } },
        { name = "Char", names = { "char", "Character" } },
        { name = "Short", names = { "short", "Short" } },
        { name = "Int", names = { "int", "Integer" } },
        { name = "Long", names = { "long", "Long" } },
        { name = "Float", names = { "float", "Float" } },
        { name = "Double", names = { "double", "Double" } },
        { name = "BooleanArray", names = { "boolean[]" } },
        { name = "ByteArray", names = { "byte[]" } },
        { name = "CharArray", names = { "char[]" } },
        { name = "IntArray", names = { "int[]" } },
        { name = "LongArray", names = { "long[]" } },
        { name = "FloatArray", names = { "float[]" } },
        { name = "DoubleArray", names = { "double[]" } },
        { name = "MutableIterable", names = { "Iterable" } },
        { name = "MutableCollection", names = { "Collection" } },
        { name = "MutableList", names = { "List" } },
        { name = "MutableSet", names = { "Set" } },
        { name = "MutableMap", names = { "Map" } },
      },
    },
    callable_fields = true, -- `val load: (String) -> Int`
  },

  -- A multiplatform `expect class` and each `actual class`: source sets of one module.
  reopened = { package_files = { "build.gradle.kts" } },

  entrypoints = {
    functions = { "main" },
    private_decorators = {
      "Deprecated", "Suppress", "OptIn", "PublishedApi", "Throws", "JvmStatic", "JvmField",
      "JvmOverloads", "JvmName", "JvmInline", "JvmSynthetic", "Synchronized", "Volatile",
      "Transient", "Strictfp", "DslMarker",
    },
  },

  tests = { files = { "*Test.kt", "*Tests.kt", "*Spec.kt" } },

  completion = {
    keywords = {
      "abstract", "actual", "annotation", "as", "break", "by", "catch", "class", "companion",
      "const", "constructor", "continue", "crossinline", "data", "do", "else", "enum", "expect",
      "external", "false", "final", "finally", "for", "fun", "get", "if", "import", "in",
      "infix", "init", "inline", "inner", "interface", "internal", "is", "lateinit", "noinline",
      "null", "object", "open", "operator", "out", "override", "package", "private",
      "protected", "public", "reified", "return", "sealed", "set", "super", "suspend",
      "tailrec", "this", "throw", "true", "try", "typealias", "val", "value", "var", "vararg",
      "when", "where", "while",
    },
    snippets = {
      { label = "fun", body = "fun ${1:name}(${2}) {\n\t$0\n}" },
      { label = "data class", body = "data class ${1:Name}(val ${2:field}: ${3:String})" },
      { label = "main", body = "fun main() {\n\t$0\n}" },
      { label = "test", body = "@Test\nfun ${1:name}() {\n\t$0\n}" },
    },
  },

  -- Tier 3. Declared types, a property's or local's from its value, members
  -- through them in other files too, `companion object` members, `apply`.
  -- Unknown: what a generic function or a collection gives, a smart cast, a
  -- `by` delegate, a getter's type when only its body says it, and, in a
  -- lambda whose `this` is another object, what may be that object's.
  types = {
    style = "kotlin",
    nullish = { "null" },
    primitives = { "Int", "Long", "Double", "String", "Char", "Boolean", "Unit" },
    array_type = "Array",
    wrappers = {
      {
        types = {
          "Array", "List", "MutableList", "ArrayList", "Collection", "MutableCollection", "Iterable", "Set",
          "MutableSet", "LinkedHashSet", "HashSet", "ArrayDeque", "Sequence",
        },
        gives = {
          "[]", "for", "first()", "firstOrNull()", "last()", "lastOrNull()", "single()", "singleOrNull()",
          "find()", "findLast()", "get()", "getOrNull()", "random()", "randomOrNull()", "removeAt()",
          "removeFirst()", "removeLast()", "elementAt()", "elementAtOrNull()", "maxByOrNull()", "minByOrNull()",
          "maxBy()", "minBy()",
        },
        keeps = {
          "filter()", "filterNot()", "sortedBy()", "sortedByDescending()", "sortedWith()", "reversed()",
          "toList()", "toMutableList()", "toSet()", "take()", "takeLast()", "takeWhile()", "drop()",
          "dropLast()", "dropWhile()", "distinct()", "distinctBy()", "asSequence()", "asIterable()",
          "shuffled()", "subList()", "onEach()",
        },
        passes = {
          "forEach", "map", "filter", "filterNot", "flatMap", "mapNotNull", "any", "all", "none", "count",
          "first", "firstOrNull", "last", "lastOrNull", "single", "singleOrNull", "find", "findLast",
          "sortedBy", "sortedByDescending", "sumOf", "maxOf", "minOf", "maxByOrNull", "minByOrNull",
          "groupBy", "groupBy:2", "associateBy", "associateBy:2", "associateWith", "partition", "takeWhile",
          "dropWhile", "distinctBy", "indexOfFirst", "indexOfLast", "onEach", "removeAll", "associate",
        },
      },
      {
        types = { "Map", "MutableMap", "HashMap", "LinkedHashMap", "ConcurrentHashMap" },
        argument = 2,
        gives = { "[]", "get()", "getValue()", "getOrDefault()", "getOrPut()", "getOrElse()" },
        makes = { { type = "Collection", by = { "values" } } },
      },
      { types = { "Lazy" }, gives = { "value" } },
    },
    open_classes = true,
    static_receivers = true,
    bare_members = true,
    returns_receiver = { "apply", "also" },
    rebinds_self = { "apply", "run", "with" },
    library_self = {
      "buildString", "buildList", "buildMap", "buildSet", "sequence", "iterator", "flow", "channelFlow",
      "callbackFlow", "launch:CoroutineScope", "async:CoroutineScope", "runBlocking:CoroutineScope",
      "coroutineScope:CoroutineScope", "supervisorScope:CoroutineScope", "withContext:CoroutineScope",
      "runTest:CoroutineScope",
    },
    nodes = {
      { node = "integer_literal", role = "literal", type = "Int", value = "2147483647" },
      { node = "integer_literal", role = "literal", type = "Long" },
      { node = "hex_literal", role = "literal", type = "Int", value = "2147483647" },
      { node = "hex_literal", role = "literal", type = "Long" },
      { node = "bin_literal", role = "literal", type = "Int", value = "2147483647" },
      { node = "bin_literal", role = "literal", type = "Long" },
      { node = "long_literal", role = "literal", type = "Long" },
      { node = "real_literal", role = "literal", type = "Float", modifier = "f" },
      { node = "real_literal", role = "literal", type = "Double" },
      { node = "string_literal", role = "literal", type = "String" },
      { node = "character_literal", role = "literal", type = "Char" },
      { node = "boolean_literal", role = "literal", type = "Boolean" },
      { node = "null_literal", role = "literal", type = "null" },
      { node = "simple_identifier", role = "identifier" },
      { node = "type_identifier", role = "identifier" },
      -- One node for `Repo`, `Box<Repo>` and `shop.data.Repo` (not read).
      { node = "user_type", role = "annotation", form = "generic", name = "type_identifier", arguments = "type_arguments" },
      { node = "type_projection", role = "annotation", form = "wrapper" },
      { node = "nullable_type", role = "annotation", form = "optional" },
      { node = "parenthesized_type", role = "annotation", form = "wrapper" },

      {
        node = "property_declaration",
        role = "binding",
        name = "variable_declaration/simple_identifier",
        annotation = "variable_declaration/:",
        value = "=",
      },
      { node = "when_subject", role = "binding", name = "variable_declaration/simple_identifier", value = "=" },
      { node = "multi_variable_declaration", role = "declares", names = "variable_declaration" },
      -- A lambda's parameter; elsewhere its parent's row reads it.
      { node = "variable_declaration", role = "parameter", name = "simple_identifier", annotation = ":" },
      -- `modifier`: `vararg x: T` is an Array<T>, its modifiers the child before it.
      { node = "parameter", role = "parameter", name = "simple_identifier", annotation = ":", modifier = "vararg" },
      { node = "class_parameter", role = "parameter", name = "simple_identifier", annotation = ":" },
      {
        node = "for_statement",
        role = "declares",
        name = "variable_declaration/simple_identifier",
        names = "multi_variable_declaration",
        annotation = "variable_declaration/:",
        object = "in",
        body = "control_structure_body",
      },
      { node = "catch_block", role = "declares", name = "simple_identifier", annotation = ":", body = "statements" },

      {
        node = "function_declaration",
        role = "function",
        object = "receiver",
        name = "simple_identifier",
        parameters = "function_value_parameters",
        result = ":",
        body = "function_body",
        type_parameters = "type_parameters",
      },
      {
        node = "anonymous_function",
        role = "function",
        parameters = "function_value_parameters",
        result = ":",
        body = "function_body",
      },
      { node = "secondary_constructor", role = "function", parameters = "function_value_parameters", body = "statements" },
      { node = "lambda_literal", role = "function", parameters = "lambda_parameters", body = "statements" },
      { node = "function_body", role = "scope", value = "=" },
      { node = "anonymous_initializer", role = "scope" },
      { node = "getter", role = "scope" },
      { node = "setter", role = "scope" },
      { node = "jump_expression", role = "return", operators = { "return" } },
      -- A block's value is its last line, and its names end with it.
      { node = "statements", role = "sequence", block = true },
      { node = "control_structure_body", role = "sequence", block = true },
      { node = "if_expression", role = "branch", alternatives = { "consequence", "alternative" } },
      { node = "when_expression", role = "branch", alternatives = { "when_entry" }, block = true },
      { node = "when_entry", role = "branch", alternatives = { "control_structure_body" } },
      { node = "try_expression", role = "branch", alternatives = { "statements", "catch_block" } },
      { node = "elvis_expression", role = "branch", alternatives = { "*", "?:" }, present = "*" },

      {
        node = "class_declaration",
        role = "class",
        name = "type_identifier",
        -- `class App(val repo: Repo)`: a `val` or `var` is a property.
        parameters = "primary_constructor",
        names = "binding_pattern_kind",
        body = "class_body",
        extends = "delegation_specifier",
        type_parameters = "type_parameters",
      },
      { node = "object_declaration", role = "class", name = "type_identifier", body = "class_body" },
      { node = "companion_object", role = "class" },
      { node = "object_literal", role = "class" },

      { node = "this_expression", role = "self" },
      {
        node = "navigation_expression",
        role = "member",
        object = "*",
        property = "navigation_suffix/simple_identifier",
        optional = true,
        field = "navigation_suffix",
        operators = { "?." },
      },
      { node = "call_expression", role = "call", callee = "*", arguments = "call_suffix/value_arguments" },
      { node = "indexing_expression", role = "index", object = "*" },
      { node = "postfix_expression", role = "transparent", present = "!!" },
      { node = "parenthesized_expression", role = "transparent" },
      {
        node = "as_expression",
        role = "cast",
        annotation = "user_type",
        value = "*",
        optional = true,
        operators = { "as?" },
      },
      { node = "comparison_expression", role = "operator", type = "Boolean" },
      { node = "equality_expression", role = "operator", type = "Boolean" },
      { node = "conjunction_expression", role = "operator", type = "Boolean" },
      { node = "disjunction_expression", role = "operator", type = "Boolean" },
    },
  },
}
