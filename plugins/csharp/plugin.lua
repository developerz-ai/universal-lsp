-- The official C# plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- queries/tags.scm is the grammar's, widened to structs, enums, records,
-- properties, constructors, parameter and return types.
--
-- An ordinary `using` names a namespace that can span many project files.
-- Type aliases resolve to declarations by their qualified names.
return {
  name = "csharp",
  version = "0.1.0",
  engine = ">=1.0",
  description = "C# (xUnit, NUnit, MSTest, ASP.NET Core)",

  languages = {
    { id = "csharp", extensions = { ".cs", ".csx" }, aliases = { "cs" } },
  },

  grammar = { official = "csharp" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    locals = "queries/locals.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  extraction = {
    attribute_suffix = "Attribute", -- `[Audit]` is an `AuditAttribute`
    keywords = {
      { token = "public", visibility = "public" },
      { token = "protected", visibility = "protected" },
      { token = "private", visibility = "private" },
      { token = "internal", visibility = "internal" },
      { token = "static", modifiers = { "static" } },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "async", modifiers = { "async" } },
      { token = "override", modifiers = { "override" } },
      { token = "virtual", modifiers = { "virtual" } },
      { token = "sealed", modifiers = { "final" } },
      { token = "readonly", modifiers = { "readonly" } },
      { token = "const", modifiers = { "const" } },
      { token = "partial", modifiers = { "partial" } },
    },
  },

  -- `UserRepo repo`, `var r = new UserRepo()`; a bare `Show()` in a class is `this.Show()`.
  receivers = {
    constructors = { "@type" },
    declarations = "type_name", implicit_self = true, unseen_names = "namespace",
    callable_fields = true, -- a delegate: `deps.Load("x")`
  },

  -- A namespace is open; a type only where each part says `partial`, in one project.
  reopened = { kinds = { "module" }, package_files = { "*.csproj" } },

  entrypoints = {
    files = { "Program.cs" },
    functions = { "Main" },
    private_decorators = {
      "Obsolete", "Serializable", "NonSerialized", "Flags", "Conditional", "MethodImpl",
      "CLSCompliant", "DebuggerDisplay", "DebuggerStepThrough", "EditorBrowsable",
      "SuppressMessage", "StructLayout", "AttributeUsage", "ThreadStatic",
      "ExcludeFromCodeCoverage", "GeneratedCode", "DoesNotReturn",
    },
  },

  tests = { files = { "*Test.cs", "*Tests.cs" } },

  completion = {
    keywords = {
      "abstract", "as", "async", "await", "base", "bool", "break", "byte", "case", "catch",
      "char", "class", "const", "continue", "decimal", "default", "delegate", "do", "double",
      "else", "enum", "event", "explicit", "extern", "false", "finally", "float", "for",
      "foreach", "get", "global", "goto", "if", "implicit", "in", "init", "int", "interface",
      "internal", "is", "lock", "long", "nameof", "namespace", "new", "null", "object",
      "operator", "out", "override", "params", "partial", "private", "protected", "public",
      "readonly", "record", "ref", "required", "return", "sealed", "set", "short", "static",
      "string", "struct", "switch", "this", "throw", "true", "try", "typeof", "using", "var",
      "virtual", "void", "when", "where", "while", "with", "yield",
    },
    snippets = {
      { label = "class", body = "public class ${1:Name}\n{\n\t$0\n}" },
      { label = "prop", body = "public ${1:string} ${2:Name} { get; set; }" },
      { label = "foreach", body = "foreach (var ${1:item} in ${2:items})\n{\n\t$0\n}" },
      { label = "fact", body = "[Fact]\npublic void ${1:Name}()\n{\n\t$0\n}" },
    },
  },

  -- Tier 3. The declared types of locals, fields, properties, parameters and
  -- results, `var` from its value, `new`, and members through them, in other
  -- files too (a base, a partial class). Unknown: what a generic method or a
  -- collection gives, an awaited call of another file, accessor
  -- bodies.
  types = {
    style = "csharp",
    nullish = { "null" },
    opaque = { "var" },
    array_type = "[]",
    promise_type = "Task",
    wrappers = {
      { types = { "Task", "ValueTask" }, gives = { "await", "Result" }, keeps = { "ConfigureAwait()" } },
      {
        types = {
          "[]", "List", "IList", "IReadOnlyList", "ICollection", "IReadOnlyCollection", "Collection",
          "ObservableCollection", "IEnumerable", "IOrderedEnumerable", "IQueryable", "HashSet", "ISet",
          "SortedSet", "Queue", "Stack", "ConcurrentQueue", "ConcurrentBag", "IAsyncEnumerable",
        },
        gives = {
          "[]", "for", "First()", "FirstOrDefault()", "Last()", "LastOrDefault()", "Single()",
          "SingleOrDefault()", "ElementAt()", "ElementAtOrDefault()", "Find()", "MaxBy()", "MinBy()",
          "Dequeue()", "Peek()", "Pop()",
        },
        keeps = {
          "Where()", "OrderBy()", "OrderByDescending()", "ThenBy()", "ThenByDescending()", "Take()",
          "Skip()", "TakeWhile()", "SkipWhile()", "Distinct()", "DistinctBy()", "ToList()", "ToArray()",
          "AsEnumerable()", "AsQueryable()", "AsReadOnly()", "FindAll()", "ToHashSet()",
        },
        passes = {
          "Where", "Select", "SelectMany", "SelectMany:2", "Any", "All", "First", "FirstOrDefault", "Last",
          "LastOrDefault", "Single", "SingleOrDefault", "Count", "Sum", "Min", "Max", "MinBy", "MaxBy",
          "Average", "OrderBy", "OrderByDescending", "ThenBy", "ThenByDescending",
          "GroupBy", -- and not `GroupBy:2`, where `(key, rows) => ..` may stand
          "ToDictionary", "ToDictionary:2", "TakeWhile", "SkipWhile", "DistinctBy", "ForEach", "Find",
          "FindAll", "FindIndex", "Exists", "TrueForAll", "RemoveAll",
        },
      },
      {
        types = { "Dictionary", "IDictionary", "IReadOnlyDictionary", "ConcurrentDictionary", "SortedDictionary" },
        argument = 2,
        gives = { "[]", "GetValueOrDefault()", "GetOrAdd()" },
        makes = { { type = "ICollection", by = { "Values" } } },
      },
      { types = { "Lazy", "AsyncLocal", "ThreadLocal" }, gives = { "Value" } },
      { types = { "IEnumerator" }, gives = { "Current" } },
    },
    open_classes = true,
    static_receivers = true,
    bare_members = true,
    nodes = {
      -- The first type that holds it (`value`: the greatest it holds).
      { node = "integer_literal", role = "literal", type = "ulong", modifier = "ul" },
      { node = "integer_literal", role = "literal", type = "ulong", modifier = "lu" },
      { node = "integer_literal", role = "literal", type = "long", modifier = "l", value = "9223372036854775807" },
      { node = "integer_literal", role = "literal", type = "ulong", modifier = "l" },
      { node = "integer_literal", role = "literal", type = "uint", modifier = "u", value = "4294967295" },
      { node = "integer_literal", role = "literal", type = "ulong", modifier = "u" },
      { node = "integer_literal", role = "literal", type = "int", value = "2147483647" },
      { node = "integer_literal", role = "literal", type = "uint", value = "4294967295" },
      { node = "integer_literal", role = "literal", type = "long", value = "9223372036854775807" },
      { node = "integer_literal", role = "literal", type = "ulong" },
      { node = "real_literal", role = "literal", type = "float", modifier = "f" },
      { node = "real_literal", role = "literal", type = "decimal", modifier = "m" },
      { node = "real_literal", role = "literal", type = "double" },
      { node = "string_literal", role = "literal", type = "string" },
      { node = "verbatim_string_literal", role = "literal", type = "string" },
      { node = "raw_string_literal", role = "literal", type = "string" },
      { node = "character_literal", role = "literal", type = "char" },
      { node = "boolean_literal", role = "literal", type = "bool" },
      { node = "null_literal", role = "literal", type = "null" },
      { node = "identifier", role = "identifier" },
      { node = "implicit_parameter", role = "identifier" },
      { node = "identifier", role = "annotation", form = "named" },
      { node = "qualified_name", role = "annotation", form = "named" },
      { node = "predefined_type", role = "annotation", form = "primitive" },
      { node = "implicit_type", role = "annotation", form = "primitive" },
      { node = "nullable_type", role = "annotation", form = "optional", annotation = "type" },
      { node = "array_type", role = "annotation", form = "array", arguments = "rank" },
      { node = "generic_name", role = "annotation", form = "generic", name = "identifier", arguments = "type_argument_list" },

      -- `Store a = x, b;`: the type is the declaration's, each name a declarator.
      { node = "variable_declaration", role = "binding", names = "variable_declarator", annotation = "type" },
      { node = "variable_declarator", role = "binding", name = "name", value = "=" },
      {
        node = "field_declaration",
        role = "binding",
        names = "variable_declaration/variable_declarator",
        annotation = "variable_declaration/type",
        modifier = "static",
      },
      {
        node = "property_declaration",
        role = "binding",
        name = "name",
        annotation = "type",
        value = "value",
        modifier = "static",
      },
      { node = "parameter", role = "parameter", name = "name", annotation = "type" },
      {
        node = "foreach_statement",
        role = "declares",
        name = "left",
        annotation = "type",
        object = "right",
        body = "body",
      },
      { node = "catch_declaration", role = "declares", name = "name", annotation = "type" },
      -- `out Store s`, `is Store s`: readable only where it is one.
      { node = "declaration_expression", role = "declares", name = "name", annotation = "type" },
      { node = "declaration_pattern", role = "declares", name = "name", annotation = "type" },
      { node = "recursive_pattern", role = "declares", name = "name", annotation = "type" },
      { node = "var_pattern", role = "declares", names = "identifier" },
      { node = "tuple_pattern", role = "declares", names = "identifier" },
      { node = "parenthesized_variable_designation", role = "declares", names = "identifier" },
      -- Query syntax: its names, no types.
      { node = "query_expression", role = "declares", names = "identifier" },
      { node = "from_clause", role = "declares", name = "name" },
      { node = "join_clause", role = "declares", names = "identifier" },
      { node = "join_into_clause", role = "declares", names = "identifier" },
      { node = "let_clause", role = "declares", names = "identifier" },

      {
        node = "method_declaration",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "returns",
        body = "body",
        type_parameters = "type_parameters",
        modifier = "static",
      },
      {
        node = "local_function_statement",
        role = "function",
        name = "name",
        parameters = "parameters",
        result = "type",
        body = "body",
        type_parameters = "type_parameters",
      },
      { node = "constructor_declaration", role = "function", name = "name", parameters = "parameters", body = "body" },
      { node = "operator_declaration", role = "function", parameters = "parameters", body = "body" },
      { node = "conversion_operator_declaration", role = "function", parameters = "parameters", body = "body" },
      { node = "indexer_declaration", role = "function", parameters = "parameters", body = "value" },
      { node = "lambda_expression", role = "function", parameters = "parameters", body = "body" },
      { node = "anonymous_method_expression", role = "function", parameters = "parameters", body = "block" },
      { node = "arrow_expression_clause", role = "transparent" },
      { node = "block", role = "scope" },
      { node = "for_statement", role = "scope" },
      { node = "using_statement", role = "scope" },
      { node = "switch_section", role = "scope" },
      { node = "switch_expression_arm", role = "scope" },
      { node = "catch_clause", role = "scope" },
      { node = "return_statement", role = "return" },

      {
        node = "class_declaration",
        role = "class",
        name = "name",
        arguments = "parameter_list",
        body = "body",
        extends = "base_list",
        type_parameters = "type_parameter_list",
      },
      {
        node = "struct_declaration",
        role = "class",
        name = "name",
        arguments = "parameter_list",
        body = "body",
        extends = "base_list",
        type_parameters = "type_parameter_list",
      },
      {
        node = "record_declaration",
        role = "class",
        name = "name",
        parameters = "parameter_list",
        body = "body",
        extends = "base_list",
        type_parameters = "type_parameter_list",
      },
      {
        node = "interface_declaration",
        role = "class",
        name = "name",
        body = "body",
        extends = "base_list",
        type_parameters = "type_parameter_list",
      },
      { node = "enum_declaration", role = "class", name = "name", body = "body" },

      { node = "this", role = "self" },
      { node = "member_access_expression", role = "member", object = "expression", property = "name" },
      {
        node = "conditional_access_expression",
        role = "member",
        object = "condition",
        property = "member_binding_expression/name",
        optional = true,
      },
      { node = "invocation_expression", role = "call", callee = "function", arguments = "arguments" },
      {
        node = "object_creation_expression",
        role = "construct",
        callee = "type",
        arguments = "arguments",
      },
      -- `new Repo { Name = x }`: members of the new object, no names here.
      { node = "initializer_expression", role = "record", field = "assignment_expression", key = "left", value = "right" },
      { node = "element_access_expression", role = "index", object = "expression" },
      { node = "await_expression", role = "await" },
      { node = "postfix_unary_expression", role = "transparent", present = "!" },
      { node = "cast_expression", role = "cast", annotation = "type", value = "value" },
      { node = "as_expression", role = "cast", annotation = "right", value = "left", optional = true },
      { node = "parenthesized_expression", role = "transparent" },
      { node = "conditional_expression", role = "branch", alternatives = { "consequence", "alternative" } },
      {
        node = "binary_expression",
        role = "operator",
        field = "operator",
        operators = { "??" },
        alternatives = { "left", "right" },
        present = "left",
      },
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
