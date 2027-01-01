#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/path_encoding.hpp"
#include "index/mutation_safety.hpp"

namespace ulsp::indexer {
namespace {

using namespace analysis::extract;
namespace parse = analysis::parse;

std::string_view line_at(std::string_view text, std::size_t offset) {
    if (offset >= text.size()) {
        return {};
    }
    const auto first = offset == 0 ? 0 : text.rfind('\n', offset - 1) + 1;
    return text.substr(first, text.find('\n', offset) - first);
}

std::string_view enclosing_instance(std::string_view text, std::size_t offset) {
    while (offset > 0) {
        const auto previous = text.rfind('\n', offset - 1);
        if (previous == std::string_view::npos || previous == 0) {
            break;
        }
        offset = previous;
        const auto line = line_at(text, previous - 1);
        if (!line.empty() && line.front() != ' ' && line.front() != '\t') {
            return line.starts_with("instance ") ? line : std::string_view{};
        }
    }
    return {};
}

bool module_directive(std::string_view text, std::string_view prefix) {
    while (!text.empty()) {
        const auto end = text.find('\n');
        const auto line = text.substr(0, end);
        const auto at = line.find_first_not_of(" \t");
        if (at != std::string_view::npos && line.substr(at).starts_with(prefix)) {
            return true;
        }
        if (end == std::string_view::npos) {
            break;
        }
        text.remove_prefix(end + 1);
    }
    return false;
}

TSNode child_of_type(TSNode node, std::string_view type) {
    for (const auto child : parse::children(node)) {
        if (parse::type_of(child) == type) {
            return child;
        }
    }
    return {};
}

bool present(TSNode node) {
    return !ts_node_is_null(node) && !ts_node_is_missing(node);
}

std::string_view signature_hook(const parse::Language& language, const MutationDefinition& from,
                                std::string_view name, std::optional<std::string_view> to,
                                const std::stop_token& stop) {
    const auto& f = from.facts;
    const auto wanted = [&](std::string_view hook) { return name == hook || to == hook; };
    const bool gd = f.language == "gdscript" && wanted("_ready");
    const bool java = f.language == "java" && wanted("readObject");
    const bool zig = f.language == "zig" && wanted("build") &&
                     core::path_from_utf8(from.path).filename() == "build.zig";
    if (!(gd || java || zig) || !callable(f.defs.kind[from.def])) {
        return {};
    }

    const std::string_view candidate = gd ? "_ready" : java ? "readObject" : "build";
    const auto tree = parse::parse({language.ts_language(), from.text, nullptr, {}}, stop);
    if (!tree || stop.stop_requested()) {
        return candidate;
    }
    const auto range = f.defs.name_range[from.def].bytes;
    const auto root = ts_tree_root_node(tree.value().get());
    const auto selected = ts_node_named_descendant_for_byte_range(root, range.begin, range.end);
    const auto declaration = parse::parent_of(selected);
    const auto declared_name = parse::field(declaration, "name");
    if (ts_node_has_error(declaration) || !present(declared_name) ||
        ts_node_start_byte(declared_name) != range.begin ||
        ts_node_end_byte(declared_name) != range.end) {
        return candidate;
    }
    const auto kind = parse::type_of(declaration);
    auto parameters = parse::field(declaration, "parameters");
    if (!present(parameters)) {
        parameters = child_of_type(declaration, "parameters");
    }
    if (!present(parameters) || ts_node_has_error(parameters)) {
        return candidate;
    }
    TSNode parameter{};
    unsigned arity = 0;
    for (const auto child : parse::named_children(parameters)) {
        if (!ts_node_is_extra(child)) {
            parameter = child;
            ++arity;
        }
    }
    if (gd && kind == "function_definition" && arity == 0 &&
        module_directive(from.text, "extends ") &&
        !present(child_of_type(declaration, "static_keyword"))) {
        return "_ready";
    }
    const auto type = parse::node_text(parse::field(parameter, "type"), from.text);
    const bool build_parameter = type.find("Build") != std::string_view::npos;
    if (zig && kind == "function_declaration" && arity == 1 && build_parameter &&
        present(child_of_type(declaration, "pub"))) {
        return "build";
    }
    if (java && kind == "method_declaration" && arity == 1 &&
        (type == "ObjectInputStream" || type == "java.io.ObjectInputStream") &&
        !present(parse::field(parameter, "dimensions")) &&
        parse::type_of(parse::field(declaration, "type")) == "void_type") {
        const auto modifiers = child_of_type(declaration, "modifiers");
        const auto owner = parse::parent_of(parse::parent_of(declaration));
        const auto interfaces = child_of_type(owner, "super_interfaces");
        // Either a superclass or an interface can inherit Serializable outside
        // this file. Its spelling cannot prove the serialization hook absent.
        const bool inherited = present(child_of_type(owner, "superclass"));
        if ((present(interfaces) || inherited) && present(child_of_type(modifiers, "private")) &&
            !present(child_of_type(modifiers, "static"))) {
            return "readObject";
        }
    }
    return {};
}

bool runtime_role(const MutationDefinition& from, std::string_view name) {
    const auto& f = from.facts;
    const auto kind = f.defs.kind[from.def];
    const auto line = f.defs.name_range[from.def];
    if (f.language == "swift") {
        if (name != "description" || !holds_value(kind) ||
            (f.defs.modifiers[from.def] & modifier::static_) != 0) {
            return false;
        }
        const auto owner = f.defs.parent[from.def];
        if (owner == kNone) {
            return false;
        }
        for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
            // A supertype can require description through an inherited protocol,
            // even when its declaration is outside this file or workspace.
            if (f.refs.context[r] == RefContext::inherit && f.refs.enclosing[r] == owner) {
                return true;
            }
        }
        return false;
    }
    if (!callable(kind)) {
        return false;
    }
    if (f.language == "elixir" || f.language == "erlang") {
        const bool otp = f.language == "elixir"
                             ? module_directive(from.text, "use GenServer") ||
                                   module_directive(from.text, "@behaviour GenServer")
                             : module_directive(from.text, "-behaviour(gen_server)") ||
                                   module_directive(from.text, "-behavior(gen_server)");
        const auto takes = takes_of(f, from.def);
        const auto could_take = [&](unsigned count) {
            return !takes || (takes->least <= count && count <= takes->most);
        };
        if (name == "init") {
            return otp && could_take(1);
        }
        return otp && name == "handle_call" && could_take(3);
    }
    if (f.language == "haskell") {
        return !enclosing_instance(from.text, line.bytes.begin - line.start_col).empty();
    }
    if (f.language == "r") {
        return name.starts_with("print.");
    }
    return false;
}

} // namespace

std::optional<MutationBlocker> mutation_hook(const analysis::parse::Language& language,
                                             const MutationDefinition& from,
                                             std::optional<std::string_view> destination,
                                             const std::stop_token& stop) {
    const auto& f = from.facts;
    const auto& defs = f.defs;
    const auto def = from.def;
    const auto range = defs.name_range[def];
    const auto path = std::string(from.path);
    if ((defs.modifiers[def] & modifier::implicit) != 0) {
        return MutationBlocker{"runtime hook is called without writing its name", path,
                               range.start_line + 1};
    }
    const auto owner = defs.parent[def];
    const bool member = owner != kNone && names_type(defs.kind[owner]);
    if (member && callable(defs.kind[def]) && destination &&
        (defs.modifiers[def] & modifier::static_) == 0 &&
        language.constructs(*destination, f.str(defs.name[owner]))) {
        return MutationBlocker{"destination would declare a constructor", path,
                               range.start_line + 1};
    }
    const auto name = f.str(defs.name[def]);
    const auto hook = signature_hook(language, from, name, destination, stop);
    if ((!hook.empty() && name == hook) || runtime_role(from, name)) {
        return MutationBlocker{"runtime hook is dispatched by its name", path,
                               range.start_line + 1};
    }
    const bool gains_hook = !hook.empty() && destination == hook;
    if (destination && (gains_hook || runtime_role(from, *destination))) {
        return MutationBlocker{"destination would declare a runtime hook", path,
                               range.start_line + 1};
    }
    if (destination && f.language == "java" && names_type(defs.kind[def])) {
        return java_rename_file(language, from, *destination, stop);
    }
    return std::nullopt;
}

std::optional<MutationBlocker> java_rename_file(const parse::Language& language,
                                                const MutationDefinition& from,
                                                std::string_view destination,
                                                const std::stop_token& stop) {
    const auto current = core::path_from_utf8(from.path);
    const auto filename = core::path_from_utf8(std::string(destination) + ".java");
    if (current.filename() == filename) {
        return std::nullopt;
    }
    const auto range = from.facts.defs.name_range[from.def];
    const auto problem = [&](std::string reason) {
        return MutationBlocker{std::move(reason), std::string(from.path), range.start_line + 1};
    };
    const auto tree = parse::parse({language.ts_language(), from.text, nullptr, {}}, stop);
    if (!tree || stop.stop_requested()) {
        return problem("Java declaration could not be checked for a required filename");
    }
    const auto root = ts_tree_root_node(tree.value().get());
    if (range.bytes.begin >= range.bytes.end || range.bytes.end > from.text.size()) {
        return problem("Java declaration has a stale name range");
    }
    const auto name =
        ts_node_named_descendant_for_byte_range(root, range.bytes.begin, range.bytes.end);
    const auto cls = parse::parent_of(name);
    if (ts_node_start_byte(name) != range.bytes.begin ||
        ts_node_end_byte(name) != range.bytes.end) {
        return problem("Java declaration has a stale name range");
    }
    if ((parse::type_of(cls) != "class_declaration" &&
         parse::type_of(cls) != "interface_declaration" &&
         parse::type_of(cls) != "enum_declaration" && parse::type_of(cls) != "record_declaration" &&
         parse::type_of(cls) != "annotation_type_declaration") ||
        !ts_node_eq(parse::field(cls, "name"), name) || !ts_node_eq(parse::parent_of(cls), root)) {
        return std::nullopt;
    }
    for (const auto child : parse::children(cls)) {
        if (parse::type_of(child) == "modifiers" && present(child_of_type(child, "public"))) {
            return problem("renaming public top-level Java type in '" + std::string(from.path) +
                           "' would require filename '" +
                           core::path_to_utf8(current.parent_path() / filename) + "'");
        }
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
