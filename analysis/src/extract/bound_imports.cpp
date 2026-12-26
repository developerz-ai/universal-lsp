// The names that the imports of a file bind, as its references are read: what may have members, and
// what a bare one can mean at all.
#include "analysis/parse/parent_cache.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"

namespace ulsp::analysis::extract::detail {

std::pmr::unordered_set<std::string_view>
Collector::shadowed_imports(std::string_view language) const {
    std::pmr::unordered_set<std::string_view> out(scratch_);
    const bool script = ecmascript(language);
    if (language != "python" && language != "go" && !script) {
        return out; // an import binds no name that has members
    }
    std::pmr::unordered_set<std::string_view> inner(scratch_);
    const auto top = [](TSNode statement) {
        const auto around = parse::parent_of(statement);
        return !ts_node_is_null(around) && std::string_view(ts_node_type(around)) == "program";
    };
    for (const auto& i : imports_) {
        if (script && !ts_node_is_null(i.name) && !top(i.statement)) {
            // `const api = require("./api")` in a function is a local there, and an import.
            inner.insert(parse::node_text(i.name, source_, i.name_cut));
        } else if (!ts_node_is_null(i.name)) {
            out.insert(parse::node_text(i.name, source_, i.name_cut));
        } else if (language == "go" && !ts_node_is_null(i.source)) {
            // `import "shop/store"` binds `store`, the last part most likely.
            const auto spec = unquote(parse::node_text(i.source, source_));
            out.insert(spec.substr(spec.rfind('/') + 1));
        }
    }
    for (const auto name : inner) {
        out.erase(name);
    }
    return out;
}

std::optional<std::pmr::unordered_set<std::string_view>>
Collector::nameable(std::string_view language, const Rows& rows) const {
    if (language != "python") {
        return std::nullopt;
    }
    std::pmr::unordered_set<std::string_view> out(scratch_);
    for (const RawDef* d : rows.kept) {
        out.insert(parse::node_text(d->name, source_, d->name_cut));
    }
    for (const auto& i : imports_) {
        if (!ts_node_is_null(i.name) &&
            std::string_view(ts_node_type(i.statement)) != "import_statement") {
            out.insert(parse::node_text(i.name, source_, i.name_cut));
        }
    }
    return out.contains("*") ? std::nullopt : std::optional(std::move(out));
}

} // namespace ulsp::analysis::extract::detail
