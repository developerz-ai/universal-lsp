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
        } else if (name == "name.arguments") {
            r.kind = RoleKind::name_arguments;
        } else if (name == "name.declarator") {
            r.kind = RoleKind::name_declarator;
        } else if (name == "doc") {
            r.kind = RoleKind::doc;
        } else if (name == "doc.attribute") {
            r.kind = RoleKind::doc_attribute;
        } else if (name == "qualifier" || name == "qualifier.absolute" ||
                   name == "qualifier.prefix" || name == "qualifier.targets") {
            r.kind = RoleKind::qualifier;
            r.label = name.substr(9); // ".absolute", ".prefix" or empty
        } else if (name == "receiver" || name == "receiver.unnamed" ||
                   name == "receiver.interface") {
            r.kind = RoleKind::receiver;
            r.label = name.substr(8); // ".unnamed", ".interface" or empty
        } else if (name == "definition.module.section") {
            r = {.kind = RoleKind::def, .def_kind = DefKind::module, .label = ".section"};
        } else if (name == "definition.method.setter") {
            r = {.kind = RoleKind::def, .def_kind = DefKind::method, .label = ".setter"};
        } else if (name == "definition.method.static") {
            r = {.kind = RoleKind::def, .def_kind = DefKind::method, .label = ".static"};
        } else if (name == "definition.method.delegated") {
            r = {.kind = RoleKind::def, .def_kind = DefKind::method, .label = ".delegated"};
        } else if (name == "definition.section.title") {
            r = {.kind = RoleKind::def, .def_kind = DefKind::section, .label = ".title"};
        } else if (name == "definition.skip") {
            r.kind = RoleKind::def_skip;
        } else if (name == "definition.implicit") {
            r.kind = RoleKind::def_implicit;
        } else if (name == "definition.until") {
            r.kind = RoleKind::def_until;
        } else if (name == "definition.route" || name.starts_with("route.")) {
            r.kind = RoleKind::route;
        } else if (name.starts_with("definition.")) {
            r.kind = RoleKind::def;
            r.def_kind = def_kind_from_capture(name.substr(11)).value_or(DefKind::function);
            r.label = name.ends_with(".member")  ? ".member"
                      : name.ends_with(".until") ? ".until"
                                                 : "";
        } else if (name == "parameter" || name == "parameter.collector") {
            r.kind = RoleKind::parameter;
            r.label = name.substr(9); // ".collector" or empty
        } else if (name == "parameter.list") {
            r.kind = RoleKind::parameter_list;
        } else if (name == "reference.skip" || name == "reference.skip.unowned") {
            r.kind = RoleKind::ref_skip;
            r.label = name.substr(14); // ".unowned" or empty
        } else if (name == "reference.provided.not") {
            r.kind = RoleKind::ref_not_provided;
        } else if (name == "reference.local") {
            r.kind = RoleKind::ref_local;
        } else if (name == "reference.tokens") {
            r.kind = RoleKind::ref_tokens;
        } else if (name == "reference.path") {
            r.kind = RoleKind::ref_path;
        } else if (name == "reference.class") {
            r.kind = RoleKind::ref_class;
        } else if (name == "reference.parameter_read") {
            r.kind = RoleKind::ref_parameter_read;
            r.context = RefContext::read;
        } else if (name.starts_with("reference.")) {
            r.kind = RoleKind::ref;
            r.context = ref_context_from_capture(name.substr(10)).value_or(RefContext::read);
            r.label = name == "reference.inherit.unnamed"             ? ".unnamed"
                      : name == "reference.inherit.guarded"           ? ".guarded"
                      : name == "reference.inherit.singleton"         ? ".singleton"
                      : name == "reference.inherit.singleton.guarded" ? ".singleton.guarded"
                      : name == "reference.write.also"                ? ".also"
                      : name == "reference.provided"                  ? ".provided"
                      : name == "reference.association.many"          ? ".many"
                      : name.ends_with(".key")                        ? ".key"
                                                                      : "";
        } else if (name == "file.package") {
            r.kind = RoleKind::package;
        } else if (name == "file.class") {
            r.kind = RoleKind::file_class;
        } else if (name == "name.elsewhere") {
            r.kind = RoleKind::name_elsewhere;
        } else if (name == "name.here") {
            r.kind = RoleKind::name_here;
        } else if (name == "import") {
            r.kind = RoleKind::import;
        } else if (name == "import.part") {
            r.kind = RoleKind::import_part;
        } else if (name == "import.reexport") {
            r.kind = RoleKind::import_reexport;
        } else if (name == "import.project") {
            r.kind = RoleKind::import_project;
        } else if (name == "import.relative") {
            r.kind = RoleKind::import_relative;
        } else if (name == "import.source") {
            r.kind = RoleKind::import_source;
        } else if (name == "import.prefix") {
            r.kind = RoleKind::import_prefix;
        } else if (name == "import.name") {
            r.kind = RoleKind::import_name;
        } else if (name == "import.names") {
            r.kind = RoleKind::import_names;
        } else if (name == "import.wildcard") {
            r.kind = RoleKind::import_wildcard;
        } else if (name == "test") {
            r.kind = RoleKind::test;
        } else if (name == "test.suite") {
            r.kind = RoleKind::test_suite;
        } else if (name == "test.named") {
            r.kind = RoleKind::test_named;
        } else if (name.starts_with("provider")) {
            r.kind = RoleKind::provider;
            r.label = name.substr(8); // ".name", ".everywhere" or empty
        } else if (name == "test.title") {
            r.kind = RoleKind::test_title;
        } else if (name == "test.fixture") {
            r.kind = RoleKind::test_fixture;
        } else if (name == "scope.file") {
            r.kind = RoleKind::file_scope;
        } else if (name == "scope.global") {
            r.kind = RoleKind::global_scope;
        } else if (name == "scope.other_self") {
            r.kind = RoleKind::other_self_scope;
        } else if (name == "scope.receiver" || name == "scope.receiver.callee" ||
                   name == "scope.receiver.type") {
            r.kind = RoleKind::receiver_scope;
            r.label = name.substr(14); // ".callee", ".type" or empty
        } else if (name == "scope.pattern") {
            r.kind = RoleKind::pattern_scope;
        } else if (name == "binding") {
            r.kind = RoleKind::binding;
        } else if (name == "binding.type") {
            r.kind = RoleKind::binding_type;
        } else if (name.starts_with("literal.")) {
            r.kind = RoleKind::literal;
            r.label = name.substr(8);
        }
    }
    return roles;
}

} // namespace ulsp::analysis::extract::detail
