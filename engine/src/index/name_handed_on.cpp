// The import statements that are proven to take a symbol, by the name it has, from the file that
// declares it or from one that hands it on: `from .a import open` or `from .a import *` in a
// package's __init__.py, `pub use a::{Open, Shut}`. No edge says so where the file does nothing
// else with the name, and the statement is a use all the same: a rename has to write it. Scripts
// and the languages that import by whole names are asked elsewhere (FileNames::linked).
#include "analysis/resolve/python_bound.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::FileFacts;

namespace {

/// A barrel of a barrel: further than that nobody hands a name on.
constexpr int most_hops = 3;

/// The module that an import whose text is `spec` takes `name` from: `a` of Rust's `a::Open` and
/// `a::{Open, Shut}`, `a::b` of `a::{b::Open, Shut}`. "" where a group has another.
std::string module_of(std::string_view spec, std::string_view name, std::string_view language) {
    if (language != "rust") {
        return std::string(spec);
    }
    const auto group = spec.find("::{");
    if (group == std::string_view::npos) {
        return std::string(spec.substr(0, std::min(spec.rfind("::"), spec.size())));
    }
    std::string module(spec.substr(0, group));
    auto taken = spec.substr(group + 3);
    if (taken.find('{') != std::string_view::npos) {
        return {};
    }
    const auto behind = "::" + std::string(name);
    while (!taken.empty()) {
        const auto end = std::min(taken.find(','), taken.size());
        auto item = taken.substr(0, end);
        item.remove_prefix(std::min(item.find_first_not_of(" \t\r\n"), item.size()));
        item = item.substr(0, item.find_first_of(" \t\r\n}")); // `b::Open as Till`
        if (item.ends_with(behind)) {
            return module.append("::").append(item.substr(0, item.size() - behind.size()));
        }
        taken.remove_prefix(std::min(end + 1, taken.size()));
    }
    return module;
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

/// The Python modules of an index. File `own`, which asks, has the text that `facts` are of.
class IndexedModules final : public analysis::resolve::PythonModules {
public:
    IndexedModules(const IndexSnapshot& snap, const std::filesystem::path& root, std::uint32_t own,
                   const FileFacts& facts)
        : snap_(snap), root_(root), own_(own), facts_(facts) {}

    const FileFacts* facts(std::uint32_t file) override {
        const auto& record = snap_.files()[file];
        return file == own_          ? &facts_
               : record->is_config() ? nullptr
                                     : &record->extracted->surface();
    }

    Named named(std::uint32_t file, std::uint32_t row, std::string_view item) override {
        const FileFacts& its = *facts(file);
        const std::string spec(its.str(its.imports.spec[row]));
        auto& files = files_.try_emplace(file, snap_, file, root_).first->second;
        Named out{.module = files.of(spec), .beside = {}};
        if (!item.empty()) {
            out.beside = files.of(spec + (spec.ends_with('.') ? "" : ".") + std::string(item));
        }
        return out;
    }

private:
    const IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    std::uint32_t own_;
    const FileFacts& facts_;
    std::map<std::uint32_t, NamedFiles> files_;
};

/// What two that have a say both say; `first`: nothing where it has none yet.
Has both(std::optional<Has> first, Has second) {
    return !first || *first == second                       ? second
           : *first == Has::untold || second == Has::untold ? Has::untold
                                                            : Has::either;
}

/// What the files that import statements name give by the subject's name.
class HandedOn {
public:
    HandedOn(const IndexSnapshot& snap, const NameSubject& subject,
             const std::filesystem::path& root)
        : snap_(snap), subject_(subject), root_(root) {
        for (const Namesake& other : subject.namesakes()) {
            if (snap.symbols().parent[other.first] == kNoIndex) {
                others_.push_back(snap.row_file(other.first));
            }
        }
        std::ranges::sort(others_);
    }

    /// What `import` of `file` takes by the name, whatever it calls that.
    Has taken(const FileFacts& facts, std::uint32_t file, std::uint32_t import) {
        const auto names = facts.imports.bound_count[import];
        for (std::uint32_t k = 0; k < names; ++k) {
            if (facts.language == "python") { // `import open` names the module
                const auto at = facts.imports.first_bound[import] + k;
                if (facts.str(facts.imports.exported_names[at]) == subject_.name) {
                    IndexedModules modules(snap_, root_, file, facts);
                    return of_module(modules, python_taken(modules, file, import, subject_.name));
                }
            } else if (taken_name(facts, import, k) == subject_.name) {
                return from(facts, file, import, most_hops);
            }
        }
        return Has::untold;
    }

    /// What `file`, whose facts those are, calls by the name at its top level.
    Has at_top(const FileFacts& facts, std::uint32_t file, int hops = most_hops) {
        if (facts.language == "python") {
            IndexedModules modules(snap_, root_, file, facts);
            return of_module(modules, python_bound(modules, std::span(&file, 1), subject_.name));
        }
        const bool ours = subject_.in_file(file);
        const bool other = std::ranges::binary_search(others_, file);
        const auto& imports = facts.imports;
        std::optional<Has> by_name;
        bool for_itself = false; // some of it imported, and not handed on in so many words
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto at = imports.first_bound[i] + k;
                if (facts.str(imports.bound_names[at]) == subject_.name &&
                    imports.bound_visible[at].empty()) { // else a function's own
                    const bool same = hops != 0 && taken_name(facts, i, k) == subject_.name;
                    by_name = both(by_name, same ? from(facts, file, i, hops - 1) : Has::untold);
                    for_itself = for_itself || imports.reexport[i] == 0;
                }
            }
        }
        const bool defined = ours || other;
        if (by_name) {
            return defined || (for_itself && *by_name != Has::subject) ? Has::untold : *by_name;
        }
        return ours == other ? Has::untold : ours ? Has::subject : Has::another;
    }

private:
    /// What a name of a Python module is, by what it may be bound to there.
    Has of_module(analysis::resolve::PythonModules& modules,
                  const analysis::resolve::PythonBound& bound) const {
        std::optional<Has> all;
        for (const auto [file, def] : bound.defs) {
            const FileFacts& facts = *modules.facts(file);
            const bool ours = subject_.in_file(file);
            const bool same = facts.str(facts.defs.name[def]) == subject_.name; // else an alias
            all = both(all, !same || ours == std::ranges::binary_search(others_, file) ? Has::untold
                            : ours ? Has::subject
                                   : Has::another);
        }
        if (bound.unseen || !bound.modules.empty()) { // neither is the subject
            return all == Has::subject || all == Has::either ? Has::either : Has::untold;
        }
        return all.value_or(Has::untold);
    }

    Has gives(std::uint32_t file, int hops) {
        // Once: of a hundred barrels each may hand on all the others.
        const auto [known, fresh] = known_.try_emplace({file, hops}, Has::untold);
        if (const auto& record = snap_.files()[file]; fresh && !record->is_config()) {
            known->second = at_top(record->extracted->surface(), file, hops);
        }
        return known->second;
    }

    /// What the module that `import` of `file` takes the name from gives.
    Has from(const FileFacts& facts, std::uint32_t file, std::uint32_t import, int hops) {
        const auto spec = facts.str(facts.imports.spec[import]);
        return module_gives(file, module_of(spec, subject_.name, facts.language), hops);
    }

    /// Once a file: a barrel has a line for each of its thousand.
    NamedFiles& named_in(std::uint32_t file) {
        return named_.try_emplace(file, snap_, file, root_).first->second;
    }

    /// What the files that `file` calls `spec` all give.
    Has module_gives(std::uint32_t file, std::string_view spec, int hops) {
        std::optional<Has> all;
        for (const auto each : named_in(file).of(spec)) {
            all = both(all, gives(each, hops));
        }
        return all.value_or(Has::untold);
    }

    const IndexSnapshot& snap_;
    const NameSubject& subject_;
    const std::filesystem::path& root_;
    std::map<std::uint32_t, NamedFiles> named_;
    std::vector<std::uint32_t> others_; // the files with another definition of the name, sorted
    std::map<std::pair<std::uint32_t, int>, Has> known_;
};

} // namespace

Has FileNames::handed(const NameSubject& subject, const NamePlace& place, std::uint32_t begin,
                      std::uint32_t end) {
    if (subject.member || subject.nested || subject.lexical) {
        return Has::untold;
    }
    const auto before = text_.substr(0, begin).find_last_not_of(" \t\r\n");
    if (const auto import = import_at(begin, end)) {
        const auto head =
            before == std::string_view::npos ? std::string_view{} : text_.substr(0, before + 1);
        const bool alias = head.ends_with("as") && before + 1 != begin &&
                           (head.size() == 2 || !name_byte(head[head.size() - 3]));
        return alias ? Has::untold
                     : HandedOn(snap_, subject, words_.root()).taken(*facts_, file_, *import);
    }
    // `__all__ = ["open"]`: what this file calls by the name.
    if (language_->id() != "python" || before == std::string_view::npos ||
        (text_[before] != '"' && text_[before] != '\'')) {
        return Has::untold;
    }
    if (subject.in_file(file_) && !proves(subject, place, begin)) {
        return Has::untold;
    }
    return HandedOn(snap_, subject, words_.root()).at_top(*facts_, file_);
}

bool FileNames::bound_elsewhere(const NameSubject& subject, std::string_view name,
                                std::uint32_t begin) {
    if (language_->id() != "python") {
        return false;
    }
    IndexedModules modules(snap_, words_.root(), file_, *facts_);
    const auto& imports = facts_->imports;
    auto has = python_bound(modules, std::span(&file_, 1), name,
                            runs_at(*facts_, begin, enclosing(begin)));
    for (const auto row : binding(name, begin)) {
        for (std::uint32_t k = 0; k < imports.bound_count[row]; ++k) {
            const auto at = imports.first_bound[row] + k;
            if (!imports.bound_visible[at].empty() &&
                facts_->str(imports.bound_names[at]) == name) { // of a function around it
                has = python_taken(modules, file_, row, facts_->str(imports.exported_names[at]));
            }
        }
    }
    const auto its = [&](std::uint32_t file) { return subject.in_file(file); };
    const bool nothing = has.things == 0 && !has.unseen; // `self`, a class in a class
    return !nothing && !(has.one() && std::ranges::all_of(has.modules, its) &&
                         std::ranges::all_of(has.defs, its, &analysis::resolve::SymRef::file));
}

} // namespace ulsp::indexer
