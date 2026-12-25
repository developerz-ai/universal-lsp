// The import statements that are proven to take a symbol, by the name it has, from the file that
// declares it or from one that hands it on: `export { open } from './a'`, `from .a import open` in
// a package's __init__.py, `pub use a::{Open, Shut}`. No edge says so where the file does nothing
// else with the name, and the statement is a use all the same: a rename has to write it.
#include "index/name_verdict.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::graph::EdgeKind;

namespace {

/// A barrel of a barrel: further than that nobody hands a name on.
constexpr int most_hops = 3;

/// The module that an import whose text is `spec` takes `name` from: `a` of Rust's `a::Open` and
/// `a::{Open, Shut}`. "" for one that a group has behind a path of its own (`a::{b::Open}`).
std::string_view module_of(std::string_view spec, std::string_view name,
                           std::string_view language) {
    if (language != "rust") {
        return spec;
    }
    const auto group = spec.find("::{");
    if (group == std::string_view::npos) {
        return spec.substr(0, std::min(spec.rfind("::"), spec.size()));
    }
    const auto taken = spec.substr(group + 3);
    const bool path = taken.find('{') != std::string_view::npos ||
                      taken.find("::" + std::string(name)) != std::string_view::npos;
    return path ? std::string_view{} : spec.substr(0, group);
}

/// What the module calls the `k`th name that import `import` binds.
std::string_view taken_name(const FileFacts& facts, std::uint32_t import, std::uint32_t k) {
    const auto& imports = facts.imports;
    const auto at = imports.first_bound[import] + k;
    const auto exported = at < imports.exported_names.size() ? facts.str(imports.exported_names[at])
                                                             : std::string_view{};
    return exported.empty()
               ? taken_from(facts.str(imports.spec[import]), facts.str(imports.bound_names[at]))
               : exported;
}

/// Whether the files that `import` of `file` names all give the subject by its name.
class HandedOn {
public:
    HandedOn(const IndexSnapshot& snap, const NameSubject& subject)
        : snap_(snap), subject_(subject) {}

    bool taken(const FileFacts& facts, std::uint32_t file, std::uint32_t import,
               int hops = most_hops) const {
        const auto names = facts.imports.bound_count[import];
        for (std::uint32_t k = 0; k < names; ++k) {
            if (taken_name(facts, import, k) == subject_.name) {
                return from(facts, file, import, hops);
            }
        }
        return false;
    }

private:
    bool from(const FileFacts& facts, std::uint32_t file, std::uint32_t import, int hops) const {
        const auto spec =
            module_of(facts.str(facts.imports.spec[import]), subject_.name, facts.language);
        std::vector<std::uint32_t> files;
        for (const QueryEdge& e : snap_.graph().out(snap_.file_node(file))) {
            const NodeRef& to = snap_.graph().ref(e.node);
            if (e.kind == EdgeKind::imports && to.row == kNoIndex &&
                spec_names(spec, snap_.files()[to.file]->path)) {
                files.push_back(to.file);
            }
        }
        return !files.empty() &&
               std::ranges::all_of(files, [&](std::uint32_t f) { return gives(f, hops); });
    }

    /// Whether what `file` calls by the subject's name at its top level is the subject.
    bool gives(std::uint32_t file, int hops) const {
        const bool ours = subject_.in_file(file);
        const bool another = std::ranges::any_of(subject_.namesakes(), [&](const Namesake& other) {
            return snap_.row_file(other.first) == file && other.second.empty();
        });
        if (another || snap_.files()[file]->is_config()) {
            return false;
        }
        const auto& facts = snap_.files()[file]->extracted->surface();
        const auto& imports = facts.imports;
        bool all = false; // `export * from './a'`
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto bound = facts.str(imports.bound_names[imports.first_bound[i] + k]);
                if (bound == subject_.name) { // by name before any `*`
                    // `try: from other import Open`, `except ImportError: class Open`: either.
                    return !ours && hops != 0 && taken_name(facts, i, k) == subject_.name &&
                           from(facts, file, i, hops - 1);
                }
            }
            all = all || (!ours && hops != 0 && imports.reexport[i] != 0 &&
                          imports.bound_count[i] == 0 && from(facts, file, i, hops - 1));
        }
        return ours || all;
    }

    const IndexSnapshot& snap_;
    const NameSubject& subject_;
};

} // namespace

bool FileNames::takes(const NameSubject& subject, const NamePlace& place, std::uint32_t begin,
                      std::uint32_t end) {
    if (subject.member || subject.nested || subject.lexical) {
        return false;
    }
    const auto before = text_.substr(0, begin).find_last_not_of(" \t\r\n");
    const HandedOn handed(snap_, subject);
    if (const auto import = import_at(begin, end)) {
        const auto head =
            before == std::string_view::npos ? std::string_view{} : text_.substr(0, before + 1);
        const bool alias = head.ends_with("as") && before + 1 != begin &&
                           (head.size() == 2 || !name_byte(head[head.size() - 3]));
        return !alias && handed.taken(*facts_, file_, *import);
    }
    // `__all__ = ["open"]`: what this file calls by the name.
    if (language_->id() != "python" || before == std::string_view::npos ||
        (text_[before] != '"' && text_[before] != '\'')) {
        return false;
    }
    const auto rows = binding(subject.name, begin);
    return rows.size() == 1 ? handed.taken(*facts_, file_, rows.front())
                            : rows.empty() && proves(subject, place, begin);
}

} // namespace ulsp::indexer
