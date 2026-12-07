// Built-in rules for the compiled, statically typed family: C, C++, Go, Java, Rust.
#include "builtin_rules.hpp"

namespace ulsp::analysis::extract::detail {
namespace {

KeywordRule vis(const char* token, Visibility v) {
    return {token, v, 0};
}

KeywordRule mod(const char* token, std::uint16_t m) {
    return {token, Visibility::unspecified, m};
}

constexpr const char* kCCalls = R"scm(
(call_expression function: (identifier) @name) @reference.call
(call_expression function: (field_expression field: (field_identifier) @name)) @reference.call
(preproc_include path: (_) @import.source) @import
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type
)scm";

} // namespace

ExtractionRules c_rules() {
    ExtractionRules r;
    r.facts_query = std::string(kCCalls) + R"scm(
(function_definition
  declarator: (function_declarator declarator: (identifier) @name)) @definition.function
(function_definition
  declarator: (pointer_declarator declarator: (function_declarator declarator: (identifier) @name))) @definition.function
)scm";
    r.keywords = {mod("static", modifier::static_), mod("const", modifier::const_)};
    return r;
}

ExtractionRules cpp_rules() {
    ExtractionRules r;
    r.facts_query = std::string(kCCalls) + R"scm(
(function_definition
  declarator: (function_declarator declarator: [(identifier) (field_identifier)] @name)) @definition.function
(function_definition
  declarator: (function_declarator
    declarator: (qualified_identifier scope: (_) @qualifier name: (_) @name))) @definition.method
(field_declaration_list
  (function_definition
    declarator: (function_declarator declarator: (field_identifier) @name)) @definition.method)
(namespace_definition name: (namespace_identifier) @name) @definition.module
(call_expression function: (qualified_identifier name: (identifier) @name)) @reference.call
(new_expression type: (type_identifier) @name) @reference.instantiate
(base_class_clause (type_identifier) @name) @reference.inherit
(using_declaration (qualified_identifier) @import.source) @import
(function_definition
  declarator: (function_declarator
    declarator: (identifier) @_m (#any-of? @_m "TEST" "TEST_F" "TEST_P")
    parameters: (parameter_list) @name)) @test
)scm";
    r.qualifier = "::";
    r.keywords = {mod("static", modifier::static_), mod("virtual", modifier::virtual_),
                  mod("constexpr", modifier::const_), mod("const", modifier::const_)};
    return r;
}

ExtractionRules go_rules() {
    ExtractionRules r;
    r.facts_query = R"scm(
(method_declaration
  receiver: (parameter_list
    (parameter_declaration
      type: [(type_identifier) @qualifier (pointer_type (type_identifier) @qualifier)]))
  name: (field_identifier) @name) @definition.method
(source_file (const_declaration (const_spec name: (identifier) @name) @definition.constant))
(source_file (var_declaration (var_spec name: (identifier) @name) @definition.variable))
(field_declaration name: (field_identifier) @name) @definition.field
(import_spec path: (_) @import.source) @import
(import_spec name: (_) @import.name path: (_) @import.source) @import
(composite_literal type: (type_identifier) @name) @reference.instantiate
(assignment_statement left: (expression_list (identifier) @name)) @reference.write
((function_declaration name: (identifier) @name) @test
  (#match? @name "^(Test|Benchmark|Fuzz|Example)"))
)scm";
    r.name_visibility = NameVisibility::capitalized_is_public;
    return r;
}

ExtractionRules java_rules() {
    ExtractionRules r;
    r.facts_query = R"scm(
(constructor_declaration name: (identifier) @name) @definition.method
(enum_declaration name: (identifier) @name) @definition.class
(field_declaration declarator: (variable_declarator name: (identifier) @name)) @definition.field
(import_declaration (scoped_identifier) @import.source) @import
(import_declaration (scoped_identifier name: (identifier) @import.name)) @import
(marker_annotation name: (identifier) @name) @reference.decorate
(annotation name: (identifier) @name) @reference.decorate
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type
(method_declaration
  (modifiers (marker_annotation name: (identifier) @_a (#eq? @_a "Test")))
  name: (identifier) @name) @test
)scm";
    r.keywords = {vis("public", Visibility::public_),   vis("protected", Visibility::protected_),
                  vis("private", Visibility::private_), mod("static", modifier::static_),
                  mod("abstract", modifier::abstract_), mod("final", modifier::final_)};
    return r;
}

ExtractionRules rust_rules() {
    ExtractionRules r;
    r.facts_query = R"scm(
(mod_item body: (declaration_list (function_item name: (identifier) @name) @definition.function))
(impl_item
  type: [(type_identifier) @qualifier (generic_type type: (type_identifier) @qualifier)]
  body: (declaration_list (function_item name: (identifier) @name) @definition.method))
(const_item name: (identifier) @name) @definition.constant
(static_item name: (identifier) @name) @definition.constant
(field_declaration name: (field_identifier) @name) @definition.field
(use_declaration argument: (_) @import.source) @import
(use_declaration argument: (identifier) @import.name) @import
(use_declaration argument: (scoped_identifier name: (identifier) @import.name)) @import
(use_declaration argument: (use_as_clause alias: (identifier) @import.name)) @import
(use_declaration argument: (scoped_use_list list: (use_list (identifier) @import.name))) @import
(use_declaration
  argument: (scoped_use_list list: (use_list (scoped_identifier name: (identifier) @import.name)))) @import
(call_expression function: (scoped_identifier name: (identifier) @name)) @reference.call
(struct_expression name: (type_identifier) @name) @reference.instantiate
(attribute_item (attribute (identifier) @name)) @reference.decorate
(assignment_expression left: (identifier) @name) @reference.write
(type_identifier) @name @reference.type
((attribute_item (attribute (identifier) @_t (#eq? @_t "test")))
  .
  (function_item name: (identifier) @name) @test)
((mod_item name: (identifier) @name) @test.suite (#eq? @name "tests"))
)scm";
    r.qualifier = "::";
    r.keywords = {vis("pub", Visibility::public_), vis("crate", Visibility::internal),
                  mod("async", modifier::async_), mod("const", modifier::const_)};
    return r;
}

} // namespace ulsp::analysis::extract::detail
