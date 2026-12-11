// The capture vocabulary (analysis/extract/rules.hpp) read as roles: what
// each capture of a tags or facts query means to the Collector.
#include "collector.hpp"

namespace ulsp::analysis::extract::detail {

std::pmr::vector<Role> roles_for(const parse::CompiledQuery& query,
                                 std::pmr::memory_resource* scratch) {
    std::pmr::vector<Role> roles(query.capture_count(), scratch);
    for (std::uint32_t i = 0; i < query.capture_count(); ++i) {
        const auto name = query.capture_name(i);
        Role& r = roles[i];
        if (name == "name") {
            r.kind = RoleKind::name;
        } else if (name == "name.path") {
            r.kind = RoleKind::name_path;
        } else if (name == "doc") {
            r.kind = RoleKind::doc;
        } else if (name == "qualifier" || name == "qualifier.absolute" ||
                   name == "qualifier.prefix" || name == "qualifier.targets") {
            r.kind = RoleKind::qualifier;
            r.label = name.substr(9); // ".absolute", ".prefix" or empty
        } else if (name == "definition.module.section") {
            r = {.kind = RoleKind::def, .def_kind = DefKind::module, .label = ".section"};
        } else if (name.starts_with("definition.")) {
            r.kind = RoleKind::def;
            r.def_kind = def_kind_from_capture(name.substr(11)).value_or(DefKind::function);
        } else if (name == "reference.class") {
            r.kind = RoleKind::ref_class;
        } else if (name == "reference.parameter_read") {
            r.kind = RoleKind::ref_parameter_read;
            r.context = RefContext::read;
        } else if (name.starts_with("reference.")) {
            r.kind = RoleKind::ref;
            r.context = ref_context_from_capture(name.substr(10)).value_or(RefContext::read);
        } else if (name == "file.package") {
            r.kind = RoleKind::package;
        } else if (name == "import") {
            r.kind = RoleKind::import;
        } else if (name == "import.reexport") {
            r.kind = RoleKind::import_reexport;
        } else if (name == "import.namespace") {
            r.kind = RoleKind::import_namespace;
        } else if (name == "import.source") {
            r.kind = RoleKind::import_source;
        } else if (name == "import.name") {
            r.kind = RoleKind::import_name;
        } else if (name == "import.wildcard") {
            r.kind = RoleKind::import_wildcard;
        } else if (name == "test") {
            r.kind = RoleKind::test;
        } else if (name == "test.suite") {
            r.kind = RoleKind::test_suite;
        } else if (name == "scope.file") {
            r.kind = RoleKind::file_scope;
        } else if (name.starts_with("literal.")) {
            r.kind = RoleKind::literal;
            r.label = name.substr(8);
        } else if (name == "namespace_alias.name") {
            r.kind = RoleKind::namespace_alias_name;
        } else if (name == "namespace_alias.target") {
            r.kind = RoleKind::namespace_alias_target;
        } else if (name == "inline_namespace.name") {
            r.kind = RoleKind::inline_namespace_name;
        } else if (name == "inline_namespace.inline_keyword") {
            r.kind = RoleKind::inline_namespace_inline_keyword;
        } else if (name == "using_enum.target") {
            r.kind = RoleKind::using_enum_target;
        } else if (name == "class_scope_using.target") {
            r.kind = RoleKind::class_using_target;
        } else if (name == "namespace_using_directive.ns") {
            r.kind = RoleKind::using_directive_namespace;
        } else if (name == "namespace_using_declaration.target") {
            r.kind = RoleKind::namespace_using_declaration;
        } else if (name == "block_scope_using.namespace") {
            r.kind = RoleKind::block_using_namespace;
        } else if (name == "block_scope_using.target") {
            r.kind = RoleKind::block_using_target;
        }
    }
    return roles;
}

} // namespace ulsp::analysis::extract::detail
