// Built-in rules for the dynamic family: JavaScript, TypeScript/TSX, Python,
// Ruby, Lua — plus Markdown, whose only rule is injecting fenced code.
#include "builtin_rules.hpp"

namespace ulsp::analysis::extract::detail {
namespace {

KeywordRule vis(const char* token, Visibility v) {
    return {token, v, 0};
}

KeywordRule mod(const char* token, std::uint16_t m) {
    return {token, Visibility::unspecified, m};
}

// Shared by JavaScript and TypeScript: the ESM/CJS import forms, writes,
// decorators and the mocha/jest/vitest test vocabulary.
constexpr const char* kEcmaFacts = R"scm(
((comment)* @doc
  .
  (export_statement declaration: (function_declaration name: (identifier) @name) @definition.function)
  (#select-adjacent! @doc @definition.function))
((comment)* @doc
  .
  (export_statement declaration: (class_declaration name: (_) @name) @definition.class)
  (#select-adjacent! @doc @definition.class))
(import_statement source: (string) @import.source) @import
(import_statement (import_clause (identifier) @import.name)) @import
(import_statement (import_clause (namespace_import (identifier) @import.name))) @import
(import_statement
  (import_clause (named_imports [
    (import_specifier alias: (identifier) @import.name)
    (import_specifier name: (identifier) @import.name !alias)]))) @import
(lexical_declaration
  (variable_declarator
    name: (identifier) @import.name
    value: (call_expression
      function: (identifier) @_req (#eq? @_req "require")
      arguments: (arguments . (string) @import.source)))) @import
(assignment_expression left: (identifier) @name) @reference.write
(decorator (identifier) @name) @reference.decorate
(decorator (call_expression function: (identifier) @name)) @reference.decorate
(call_expression
  function: (identifier) @_f (#any-of? @_f "describe" "suite" "context")
  arguments: (arguments . (string) @name)) @test.suite
(call_expression
  function: (identifier) @_f (#any-of? @_f "it" "test" "specify")
  arguments: (arguments . (string) @name)) @test
)scm";

std::vector<KeywordRule> ecma_keywords() {
    return {mod("async", modifier::async_), mod("static", modifier::static_),
            mod("export", modifier::exported), mod("const", modifier::const_)};
}

} // namespace

ExtractionRules javascript_rules() {
    ExtractionRules r;
    r.facts_query = std::string(kEcmaFacts) + R"scm(
(class_heritage (identifier) @name) @reference.inherit
(class_heritage (member_expression property: (property_identifier) @name)) @reference.inherit
)scm";
    r.keywords = ecma_keywords();
    r.wrappers = {"export_statement"};
    return r;
}

ExtractionRules typescript_rules() {
    ExtractionRules r;
    r.facts_query = std::string(kEcmaFacts) + R"scm(
((comment)* @doc
  .
  (export_statement declaration: (abstract_class_declaration name: (_) @name) @definition.class)
  (#select-adjacent! @doc @definition.class))
(class_heritage (extends_clause value: (identifier) @name)) @reference.inherit
(class_heritage (implements_clause (type_identifier) @name)) @reference.inherit
(extends_type_clause (type_identifier) @name) @reference.inherit
(type_alias_declaration name: (type_identifier) @name) @definition.type
(enum_declaration name: (identifier) @name) @definition.type
(public_field_definition name: (property_identifier) @name) @definition.field
(property_signature name: (property_identifier) @name) @definition.field
(type_annotation (type_identifier) @name) @reference.type
)scm";
    auto keywords = ecma_keywords();
    keywords.push_back(vis("public", Visibility::public_));
    keywords.push_back(vis("protected", Visibility::protected_));
    keywords.push_back(vis("private", Visibility::private_));
    keywords.push_back(mod("abstract", modifier::abstract_));
    keywords.push_back(mod("readonly", modifier::readonly_));
    keywords.push_back(mod("override", modifier::override_));
    r.keywords = std::move(keywords);
    r.wrappers = {"export_statement"};
    return r;
}

ExtractionRules python_rules() {
    ExtractionRules r;
    r.facts_query = R"scm(
(class_definition
  body: (block [
    (function_definition name: (identifier) @name) @definition.method
    (decorated_definition definition: (function_definition name: (identifier) @name) @definition.method)]))
(function_definition
  name: (identifier) @name
  body: (block . (expression_statement (string) @doc))) @definition.function
(class_definition
  name: (identifier) @name
  body: (block . (expression_statement (string) @doc))) @definition.class
(import_statement name: (dotted_name) @import.source @import.name) @import
(import_statement
  name: (aliased_import name: (dotted_name) @import.source alias: (identifier) @import.name)) @import
(import_from_statement module_name: (_) @import.source) @import
(import_from_statement name: (dotted_name) @import.name) @import
(import_from_statement name: (aliased_import alias: (identifier) @import.name)) @import
(class_definition superclasses: (argument_list (identifier) @name)) @reference.inherit
(class_definition superclasses: (argument_list (attribute attribute: (identifier) @name))) @reference.inherit
(decorator (identifier) @name) @reference.decorate
(decorator (attribute attribute: (identifier) @name)) @reference.decorate
(decorator (call function: (identifier) @name)) @reference.decorate
(decorator (call function: (attribute attribute: (identifier) @name))) @reference.decorate
(assignment left: (identifier) @name) @reference.write
(type (identifier) @name) @reference.type
((function_definition name: (identifier) @name) @test (#match? @name "^test"))
((class_definition name: (identifier) @name) @test.suite (#match? @name "^Test"))
)scm";
    r.keywords = {mod("async", modifier::async_), mod("staticmethod", modifier::static_),
                  mod("abstractmethod", modifier::abstract_)};
    r.wrappers = {"decorated_definition"};
    r.name_visibility = NameVisibility::underscore_is_private;
    return r;
}

ExtractionRules ruby_rules() {
    ExtractionRules r;
    r.facts_query = R"scm(
(call
  method: (identifier) @_m (#any-of? @_m "require" "require_relative" "load")
  arguments: (argument_list . (string (string_content) @import.source))) @import
(class superclass: (superclass (constant) @name)) @reference.inherit
(class superclass: (superclass (scope_resolution name: (constant) @name))) @reference.inherit
(call
  method: (identifier) @_m (#any-of? @_m "include" "extend" "prepend")
  arguments: (argument_list (constant) @name)) @reference.inherit
(call receiver: (constant) @name method: (identifier) @_new (#eq? @_new "new")) @reference.instantiate
(assignment left: (identifier) @name) @reference.write
(call
  method: (identifier) @_m (#any-of? @_m "describe" "context")
  arguments: (argument_list . [(string) (constant) (scope_resolution)] @name)) @test.suite
(call
  method: (identifier) @_m (#any-of? @_m "it" "specify" "test")
  arguments: (argument_list . (string) @name)) @test
((method name: (identifier) @name) @test (#match? @name "^test_"))
)scm";
    // Backs tags.scm's `#is-not? local`: a bare identifier is a call unless a
    // parameter or assignment in an enclosing scope defined it first.
    r.locals_query = R"scm(
[(method) (singleton_method) (block) (do_block) (lambda) (class) (module)] @local.scope
(method_parameters (identifier) @local.definition)
(lambda_parameters (identifier) @local.definition)
(block_parameters (identifier) @local.definition)
(optional_parameter name: (identifier) @local.definition)
(keyword_parameter name: (identifier) @local.definition)
(splat_parameter name: (identifier) @local.definition)
(hash_splat_parameter name: (identifier) @local.definition)
(block_parameter name: (identifier) @local.definition)
(assignment left: (identifier) @local.definition)
(operator_assignment left: (identifier) @local.definition)
(left_assignment_list (identifier) @local.definition)
)scm";
    r.qualifier = "::";
    return r;
}

ExtractionRules lua_rules() {
    ExtractionRules r;
    r.facts_query = R"scm(
(function_declaration
  name: (dot_index_expression table: (_) @qualifier field: (identifier) @name)) @definition.function
(function_declaration
  name: (method_index_expression table: (_) @qualifier method: (identifier) @name)) @definition.method
(chunk
  (function_call
    name: (identifier) @_r (#eq? @_r "require")
    arguments: (arguments . (string content: (string_content) @import.source))) @import)
(block
  (function_call
    name: (identifier) @_r (#eq? @_r "require")
    arguments: (arguments . (string content: (string_content) @import.source))) @import)
(variable_declaration
  (assignment_statement
    (variable_list . name: (identifier) @import.name)
    (expression_list . value: (function_call
      name: (identifier) @_r (#eq? @_r "require")
      arguments: (arguments . (string content: (string_content) @import.source)))))) @import
(assignment_statement (variable_list name: (identifier) @name)) @reference.write
(function_call
  name: (identifier) @_f (#eq? @_f "describe")
  arguments: (arguments . (string content: (string_content) @name))) @test.suite
(function_call
  name: (identifier) @_f (#eq? @_f "it")
  arguments: (arguments . (string content: (string_content) @name))) @test
)scm";
    r.keywords = {vis("local", Visibility::private_)};
    return r;
}

ExtractionRules markdown_rules() {
    ExtractionRules r;
    r.injections_query = R"scm(
(fenced_code_block
  (info_string (language) @injection.language)
  (code_fence_content) @injection.content)
)scm";
    return r;
}

} // namespace ulsp::analysis::extract::detail
