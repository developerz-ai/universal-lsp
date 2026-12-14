-- The official PHP plugin. Reference: plugins/lua/plugin.lua,
-- docs/plugins/authoring.md; every key: docs/plugins/schema.md.
-- queries/tags.scm is the grammar's, adapted. The grammar is `php`: PHP with
-- the HTML around `<?php`.
--
-- require/include name a file and resolve below. `use A\B\C` (it binds a
-- name; a require binds none) names a class and resolves natively through
-- composer.json PSR-4 (analysis/src/resolve), external when no rule maps it.
return {
  name = "php",
  version = "0.1.0",
  engine = ">=0.0",
  description = "PHP 7-8 (PHPUnit, Pest, Laravel, Symfony)",

  languages = {
    { id = "php", extensions = { ".php", ".phtml" }, filenames = { "artisan" }, shebangs = { "php" } },
  },

  grammar = { official = "php" },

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
      { token = "public", visibility = "public" },
      { token = "protected", visibility = "protected" },
      { token = "private", visibility = "private" },
      { token = "static", modifiers = { "static" } },
      { token = "abstract", modifiers = { "abstract" } },
      { token = "final", modifiers = { "final" } },
      { token = "readonly", modifiers = { "readonly" } },
    },
  },

  -- Only functions open a scope: PHP blocks do not.
  scopes = {
    scopes = {
      "program", "declaration_list", "function_definition", "method_declaration",
      "anonymous_function", "arrow_function",
    },
    definitions = {
      { node = "namespace_definition", kind = "namespace" },
      { node = "class_declaration", kind = "class" },
      { node = "interface_declaration", kind = "interface" },
      { node = "trait_declaration", kind = "trait" },
      { node = "enum_declaration", kind = "enum" },
      { node = "enum_case", kind = "enum_member" },
      { node = "function_definition", kind = "function" },
      { node = "method_declaration", kind = "method" },
      { node = "property_element", kind = "field" },
      { node = "simple_parameter", kind = "variable" },
      { node = "property_promotion_parameter", kind = "field" },
      { node = "variadic_parameter", kind = "variable" },
      { node = "catch_clause", kind = "variable" },
    },
    references = { "name", "variable_name" },
  },

  -- require 'lib/x.php': from the requiring file's dir, then the project root.
  imports = {
    nodes = {
      "require_expression",
      "require_once_expression",
      "include_expression",
      "include_once_expression",
    },
    resolvers = {
      -- A Windows spelling, `require 'lib\x.php'`, reads `\` as `/`.
      { kind = "relative", separator = "\\", suffixes = { ".php" } },
      { kind = "module", separator = "\\", roots = { "" }, suffixes = { ".php" } },
    },
  },

  -- `$repo->find()`, `UserRepo $repo`, `$r = new UserRepo()`. No implicit
  -- receiver: a bare `find()` is a function, never `$this->find()`.
  receivers = { member_access = { "arrow" }, declarations = "type_name", unseen_names = "namespace" },

  -- PHPUnit, Pest.
  test_markers = {
    files = { "tests/**/*Test.php", "test/**/*Test.php" },
    function_prefixes = { "test" },
    annotations = { "Test" },
    -- Pest.
    calls = { "it", "test", "describe" },
  },

  entrypoints = { files = { "index.php", "public/index.php", "artisan", "bin/*" } },

  frameworks = {
    -- routes/web.php: Route::get('/users/{id}', [UserController::class, 'show']).
    {
      name = "laravel",
      detect = { "artisan" },
      routes = {
        { calls = { "Route::get" }, method = "GET" },
        { calls = { "Route::post" }, method = "POST" },
        { calls = { "Route::put" }, method = "PUT" },
        { calls = { "Route::patch" }, method = "PATCH" },
        { calls = { "Route::delete" }, method = "DELETE" },
        { calls = { "Route::options" }, method = "OPTIONS" },
        { calls = { "Route::any", "Route::resource", "Route::apiResource", "Route::view", "Route::redirect" } },
        { calls = { "Route::match" }, path_argument = 2, handler_argument = 3 },
      },
    },
    -- #[Route('/users/{id}')] on the controller action.
    { name = "symfony", detect = { "symfony.lock", "bin/console" }, routes = { { calls = { "Route" } } } },
  },

  completion = {
    keywords = {
      "abstract", "and", "array", "as", "break", "callable", "case", "catch", "class", "clone",
      "const", "continue", "declare", "default", "do", "echo", "else", "elseif", "empty", "enum",
      "extends", "false", "final", "finally", "fn", "for", "foreach", "function", "global",
      "goto", "if", "implements", "include", "include_once", "instanceof", "insteadof",
      "interface", "isset", "list", "match", "namespace", "new", "null", "or", "print",
      "private", "protected", "public", "readonly", "require", "require_once", "return",
      "static", "switch", "throw", "trait", "true", "try", "unset", "use", "var", "while", "xor",
      "yield",
    },
    snippets = {
      { label = "class", body = "class ${1:Name}\n{\n\t$0\n}" },
      { label = "function", body = "function ${1:name}(${2}): ${3:void}\n{\n\t$0\n}" },
      { label = "foreach", body = "foreach (\\$${1:items} as \\$${2:item}) {\n\t$0\n}" },
      { label = "test", body = "public function test${1:Name}(): void\n{\n\t$0\n}" },
    },
  },

  string_literals = {
    { kind = "env_var", calls = { "getenv", "env" } },
    -- Laravel: DB::table("users"), Schema::create("users", ...). A model's
    -- `$table` and Doctrine's #[ORM\Table(name: "users")] are in facts.scm.
    { kind = "sql_table", calls = { "DB::table", "Schema::create", "Schema::table" } },
  },
}
