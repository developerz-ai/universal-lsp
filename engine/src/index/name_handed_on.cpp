// The import statements that are proven to take a symbol, by the name it has, from the file that
// declares it or from one that hands it on: `export { open } from './a'`, `from .a import open` or
// `from .a import *` in a package's __init__.py, `pub use a::{Open, Shut}`. No edge says so where
// the file does nothing else with the name, and the statement is a use all the same: a rename has
// to write it.
#include "analysis/extract/python_names.hpp"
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

/// What the `import *` of a Python module may give it by the subject's name, over what else does.
enum class Starred : std::uint8_t {
    nothing,
    one,    // of a file here, whichever definition that is
    unseen, // of a module that is not here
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
            if (taken_name(facts, import, k) == subject_.name) {
                return from(facts, file, import, most_hops);
            }
        }
        return Has::untold;
    }

    /// What `file`, whose facts those are, calls by the name at its top level.
    Has at_top(const FileFacts& facts, std::uint32_t file, int hops = most_hops) {
        const bool ours = subject_.in_file(file);
        const bool other = std::ranges::binary_search(others_, file);
        const auto& imports = facts.imports;
        std::optional<Has> by_name; // before any `*`
        bool for_itself = false;    // some of it imported, and not handed on in so many words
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
        const auto over = starred(facts, file, hops);
        if (by_name) {
            // `try: from other import Open`, `except ImportError: class Open`: either.
            if (ours || other || (for_itself && !handed_too(facts, file, *by_name, hops))) {
                return Has::untold;
            }
            return bound_again(*by_name, over, facts, file, hops);
        }
        if (ours || other) {
            const auto own = ours && other ? Has::untold : ours ? Has::subject : Has::another;
            return bound_again(own, over, facts, file, hops);
        }
        const auto star = hops == 0 ? Has::untold : by_star(facts, file, hops - 1);
        return over == Starred::unseen ? bound_again(star, over, facts, file, hops) : star;
    }

private:
    /// What `file` has by the name where an `import *` below `has` may bind it once more.
    Has bound_again(Has has, Starred over, const FileFacts& facts, std::uint32_t file, int hops) {
        if (over == Starred::nothing) {
            return has;
        }
        if (over == Starred::one) {
            return both(has, by_star(facts, file, hops - 1));
        }
        // One that is not here is not the subject.
        return has == Has::subject || has == Has::either ? Has::either : Has::untold;
    }

    /// Whether what a script imports by the name, `has`, is what it hands on by it: it may import
    /// one and `export * from './b'` another.
    bool handed_too(const FileFacts& facts, std::uint32_t file, Has has, int hops) {
        if (facts.language == "python") {
            return true; // see bound_again
        }
        const auto starred = hops == 0 ? Has::untold : by_star(facts, file, hops - 1);
        return starred == has || (starred == Has::untold && has == Has::subject);
    }

    Starred starred(const FileFacts& facts, std::uint32_t file, int hops) {
        auto out = Starred::nothing;
        if (hops == 0) {
            return out;
        }
        for (const auto i : analysis::extract::stars_over(facts, subject_.name)) {
            const auto files = named_in(file).of(facts.str(facts.imports.spec[i]));
            auto one = files.empty() ? Starred::unseen : Starred::nothing;
            for (const auto to : files) {
                one = std::max(one, top_of(to, hops - 1));
            }
            // One below that has it and runs whatever else does takes it from the one not seen.
            if (one != Starred::nothing && (one == Starred::unseen || out == Starred::nothing ||
                                            analysis::extract::runs_for_good(facts, i))) {
                out = one;
            }
        }
        return out;
    }

    /// The same of all that `file` may have at its top level by the name.
    Starred top_of(std::uint32_t file, int hops) {
        const auto [known, fresh] = tops_.try_emplace({file, hops}, Starred::nothing);
        const auto& record = snap_.files()[file];
        if (!fresh || record->is_config()) {
            return known->second;
        }
        const FileFacts& facts = record->extracted->surface();
        const auto& imports = facts.imports;
        bool has = subject_.in_file(file) || std::ranges::binary_search(others_, file);
        for (std::uint32_t at = 0; !has && at < imports.bound_names.size(); ++at) {
            has = facts.str(imports.bound_names[at]) == subject_.name &&
                  imports.bound_visible[at].empty();
        }
        const auto over = starred(facts, file, hops);
        return known->second = over == Starred::nothing && has ? Starred::one : over;
    }

    Has gives(std::uint32_t file, int hops) {
        // Once: of a hundred barrels each may hand on all the others.
        const auto [known, fresh] = known_.try_emplace({file, hops}, Has::untold);
        if (const auto& record = snap_.files()[file]; fresh && !record->is_config()) {
            known->second = at_top(record->extracted->surface(), file, hops);
        }
        return known->second;
    }

    /// The same of what `file` hands on whole: `export * from './a'`, Python's `from .a import *`.
    Has by_star(const FileFacts& facts, std::uint32_t file, int hops) {
        const auto& imports = facts.imports;
        const bool python = facts.language == "python";
        std::vector<std::uint32_t> stars;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            if (python ? imports.bound_count[i] == 1 &&
                             facts.str(imports.bound_names[imports.first_bound[i]]) == "*"
                       : imports.reexport[i] != 0 && imports.bound_count[i] == 0) {
                stars.push_back(i);
            }
        }
        if (stars.empty() || (python && subject_.name.starts_with('_'))) {
            return Has::untold; // `_name` not without an `__all__` that says so
        }
        std::optional<Has> all;
        for (const auto i : stars) {
            const auto has = module_gives(file, facts.str(imports.spec[i]), hops);
            all = has == Has::untold ? all : both(all, has);
        }
        return all.value_or(Has::untold);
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
    std::map<std::pair<std::uint32_t, int>, Starred> tops_;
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
    if (subject.in_file(file_)) {
        return proves(subject, place, begin) ? Has::subject : Has::untold;
    }
    return HandedOn(snap_, subject, words_.root()).at_top(*facts_, file_);
}

} // namespace ulsp::indexer
