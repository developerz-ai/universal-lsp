#include "scala_imports.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

std::string_view field_text(TSNode node, std::string_view name, std::string_view source) {
    return parse::node_text(
        ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size())),
        source);
}

} // namespace

std::vector<TSNode> scala_package(TSNode last) {
    std::vector<TSNode> out;
    for (const TSNode clause : parse::named_children(parse::parent_of(parse::parent_of(last)))) {
        // One with a body is a package in the file's.
        if (std::string_view(ts_node_type(clause)) == "package_clause" &&
            ts_node_is_null(ts_node_child_by_field_name(clause, "body", 4))) {
            out.push_back(ts_node_child_by_field_name(clause, "name", 4));
        }
    }
    return out;
}

std::string ScalaImports::whole(const std::string& path) const {
    constexpr std::string_view root = "_root_.";
    if (path.starts_with(root)) {
        return path.substr(root.size());
    }
    const auto first = std::string_view(path).substr(0, path.find('.'));
    const auto rest = path.substr(first.size());
    const auto known = std::ranges::find(above_, first, &ScalaImport::name);
    if (known != above_.end()) {
        return known->spec + rest;
    }
    if (first.empty() || first.front() < 'A' || first.front() > 'Z') {
        return path;
    }
    std::string from(facts_.package);
    from += from.empty() ? "" : ".";
    for (std::uint32_t d = 0; d < facts_.defs.size(); ++d) {
        if (facts_.str(facts_.defs.name[d]) == first && names_type(facts_.defs.kind[d])) {
            from += facts_.str(facts_.defs.qualified_name[d]);
            from += rest;
            return from;
        }
    }
    return from + path;
}

std::vector<ScalaImport> ScalaImports::of(TSNode statement) {
    std::vector<ScalaImport> out;
    std::string path;
    std::string_view last; // of `path`; empty: what it holds is imported already
    const auto add = [&](std::string_view named, std::string_view as) {
        auto spec = whole(path + (path.empty() || named.empty() ? "" : ".") + std::string(named));
        out.push_back({std::move(spec), as});
        last = {};
    };
    const auto item = [&](TSNode node) {
        const std::string_view type = ts_node_type(node);
        if (type == "namespace_wildcard") {
            add("*", {});
        } else if (type.ends_with("_renamed_identifier")) {
            const auto alias = field_text(node, "alias", source_);
            last = {};
            if (alias != "_") { // `{C => _}` hides one from the `_` beside it
                add(field_text(node, "name", source_), alias);
            }
        } else if (type == "identifier") {
            const auto name = parse::node_text(node, source_);
            add(name, name);
        }
    };
    const auto end = [&] { // `import a.b.C` ends in a name
        if (!last.empty()) {
            add({}, last);
        }
        path.clear();
    };
    for (const TSNode child : parse::children(statement)) {
        const std::string_view type = ts_node_type(child);
        if (type == ",") {
            end();
        } else if (type == "namespace_selectors") {
            for (const TSNode each : parse::named_children(child)) {
                item(each);
            }
        } else if (type == "identifier") {
            path += path.empty() ? "" : ".";
            last = parse::node_text(child, source_);
            path += last;
        } else if (ts_node_is_named(child) && !ts_node_is_extra(child)) {
            item(child);
        }
    }
    end();
    std::ranges::copy_if(out, std::back_inserter(above_),
                         [](const ScalaImport& each) { return !each.name.empty(); });
    return out;
}

} // namespace ulsp::analysis::extract::detail
