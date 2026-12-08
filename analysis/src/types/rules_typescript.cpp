#include "rules_builtin.hpp"

namespace ulsp::analysis::types {
namespace {

NodeRule row(std::string node, Role role) {
    NodeRule r;
    r.node = std::move(node);
    r.role = role;
    return r;
}

NodeRule literal(std::string node, std::string type) {
    auto r = row(std::move(node), Role::literal);
    r.type = std::move(type);
    return r;
}

NodeRule annotation(std::string node, AnnotationForm form) {
    auto r = row(std::move(node), Role::annotation);
    r.form = form;
    return r;
}

NodeRule function(std::string node) {
    auto r = row(std::move(node), Role::function);
    r.name = "name";
    r.parameters = "parameters";
    r.result = "return_type";
    r.body = "body";
    r.type_parameters = "type_parameters";
    return r;
}

NodeRule operators(std::string node, std::vector<std::string> ops, std::string type) {
    auto r = row(std::move(node), Role::operator_);
    r.field = "operator";
    r.operators = std::move(ops);
    r.type = std::move(type);
    return r;
}

NodeRule parameter(std::string node, bool optional) {
    auto r = row(std::move(node), Role::parameter);
    r.name = "pattern";
    r.annotation = "type";
    r.value = "value";
    r.optional = optional;
    return r;
}

NodeRule klass(std::string node) {
    auto r = row(std::move(node), Role::class_);
    r.name = "name";
    r.body = "body";
    r.type_parameters = "type_parameters";
    r.extends = "extends_clause";
    return r;
}

} // namespace

TypeRules typescript_rules() {
    TypeRules t;
    t.style = Style::typescript;
    t.nullish = {"undefined", "null"};
    t.opaque = {"any", "unknown", "never", "object"};
    t.array_type = "Array";
    t.promise_type = "Promise";
    auto& n = t.nodes;

    n.push_back(literal("number", "number"));
    n.push_back(literal("string", "string"));
    n.push_back(literal("template_string", "string"));
    n.push_back(literal("true", "boolean"));
    n.push_back(literal("false", "boolean"));
    n.push_back(literal("null", "null"));
    n.push_back(literal("undefined", "undefined"));

    n.push_back(annotation("type_annotation", AnnotationForm::wrapper));
    n.push_back(annotation("parenthesized_type", AnnotationForm::wrapper));
    n.push_back(annotation("predefined_type", AnnotationForm::primitive));
    n.push_back(annotation("type_identifier", AnnotationForm::named));
    n.push_back(annotation("nested_type_identifier", AnnotationForm::named));
    auto generic = annotation("generic_type", AnnotationForm::generic);
    generic.name = "name";
    generic.arguments = "type_arguments";
    n.push_back(std::move(generic));
    n.push_back(annotation("array_type", AnnotationForm::array));
    n.push_back(annotation("union_type", AnnotationForm::union_));
    n.push_back(annotation("literal_type", AnnotationForm::literal));

    auto declarator = row("variable_declarator", Role::binding);
    declarator.name = "name";
    declarator.annotation = "type";
    declarator.value = "value";
    n.push_back(std::move(declarator));
    auto assignment = row("assignment_expression", Role::binding);
    assignment.name = "left";
    assignment.value = "right";
    assignment.assign = true;
    n.push_back(std::move(assignment));

    n.push_back(parameter("required_parameter", false));
    n.push_back(parameter("optional_parameter", true));

    n.push_back(function("function_declaration"));
    n.push_back(function("generator_function_declaration"));
    n.push_back(function("function_expression"));
    n.push_back(function("arrow_function"));
    auto method = function("method_definition");
    method.modifier = "static";
    n.push_back(std::move(method));

    n.push_back(klass("class_declaration"));
    n.push_back(klass("abstract_class_declaration"));
    auto field = row("public_field_definition", Role::field);
    field.name = "name";
    field.annotation = "type";
    field.value = "value";
    field.modifier = "static";
    n.push_back(std::move(field));

    auto member = row("member_expression", Role::member);
    member.object = "object";
    member.property = "property";
    n.push_back(std::move(member));
    auto call = row("call_expression", Role::call);
    call.callee = "function";
    call.arguments = "arguments";
    n.push_back(std::move(call));
    auto construct = row("new_expression", Role::construct);
    construct.callee = "constructor";
    construct.arguments = "arguments";
    n.push_back(std::move(construct));

    n.push_back(operators("binary_expression",
                          {"-", "*", "/", "%", "**", "&", "|", "^", "<<", ">>", ">>>"}, "number"));
    n.push_back(operators("binary_expression",
                          {"<", ">", "<=", ">=", "==", "!=", "===", "!==", "instanceof", "in"},
                          "boolean"));
    n.push_back(operators("unary_expression", {"!"}, "boolean"));
    n.push_back(operators("unary_expression", {"typeof"}, "string"));
    n.push_back(operators("unary_expression", {"-", "+", "~"}, "number"));

    auto object = row("object", Role::record);
    object.field = "pair";
    object.key = "key";
    object.value = "value";
    object.shorthand = "shorthand_property_identifier";
    n.push_back(std::move(object));

    n.push_back(row("return_statement", Role::return_));
    n.push_back(row("parenthesized_expression", Role::transparent));
    n.push_back(row("non_null_expression", Role::transparent));
    n.push_back(row("satisfies_expression", Role::transparent));
    n.push_back(row("as_expression", Role::cast));
    n.push_back(row("await_expression", Role::await_));
    n.push_back(row("array", Role::array));
    auto index = row("subscript_expression", Role::index);
    index.object = "object";
    n.push_back(std::move(index));
    n.push_back(row("identifier", Role::identifier));
    n.push_back(row("this", Role::self));
    n.push_back(operators("update_expression", {"++", "--"}, "number"));
    n.push_back(row("statement_block", Role::scope));
    n.push_back(row("for_statement", Role::scope));
    auto for_in = row("for_in_statement", Role::declares);
    for_in.name = "left";
    n.push_back(std::move(for_in));
    auto catch_clause = row("catch_clause", Role::declares);
    catch_clause.name = "parameter";
    n.push_back(std::move(catch_clause));
    return t;
}

} // namespace ulsp::analysis::types
