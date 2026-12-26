#include "index/reopened.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "analysis/index/beside_code.hpp"
#include "engine/index/queries.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;
using analysis::extract::ExtractionRules;
using analysis::extract::FileFacts;
using analysis::extract::RefContext;
using analysis::extract::ReopenedRules;
using analysis::extract::UnseenNames;
using analysis::extract::Visibility;
using analysis::index::SymbolTable;
namespace modifier = analysis::extract::modifier;
namespace symbol_flags = analysis::index::symbol_flags;

const FileFacts& facts_of(const IndexSnapshot& snap, Row row) {
    return snap.files()[snap.row_file(row)]->extracted->surface();
}

const ExtractionRules* rules_of(const IndexSnapshot& snap, Row row) {
    const auto* language = snap.languages().find(snap.symbols().language(row));
    return language == nullptr ? nullptr : &language->rules();
}

/// The directories, each with its last `/`, that hold a file which marks a package.
class Packages {
public:
    Packages(const IndexSnapshot& snap, const ReopenedRules& rules)
        : nested_(rules.nested_packages) {
        for (const auto& record : snap.files()) {
            const std::string_view path = record->path;
            const auto name = path.rfind('/') + 1; // 0 for a file of the root
            if (std::ranges::any_of(rules.package_files, [&](std::string_view file) {
                    return file.starts_with('*') ? path.substr(name).ends_with(file.substr(1))
                                                 : path.substr(name) == file;
                })) {
                roots_.insert(path.substr(0, name));
            }
        }
    }

    /// That of the file at `path`; "" outside of any.
    std::string_view of(std::string_view path) const {
        std::string_view found;
        for (auto end = path.rfind('/'); end != std::string_view::npos;
             end = end == 0 ? std::string_view::npos : path.rfind('/', end - 1)) {
            if (const auto directory = path.substr(0, end + 1); roots_.contains(directory)) {
                found = directory;
                if (nested_) {
                    break;
                }
            }
        }
        return !nested_ && roots_.contains("") ? std::string_view{} : found;
    }

private:
    bool nested_;
    std::unordered_set<std::string_view> roots_; // of the snapshot's paths
};

/// The kind of a definition that others are declared in; nothing for any other. An example in a
/// document is no part of the program.
std::optional<DefKind> container_kind(const IndexSnapshot& snap, Row row) {
    const auto kind = analysis::graph::def_kind(snap.symbols().kind[row]);
    return kind && analysis::extract::owns_members(*kind) &&
                   !analysis::index::in_document(snap.symbols(), row)
               ? kind
               : std::nullopt;
}

/// Whether other files see what `row` defines by its full name.
bool shared(const IndexSnapshot& snap, Row row) {
    const auto& facts = facts_of(snap, row);
    const auto visibility = facts.defs.visibility[snap.row_def(row)];
    const bool modules = rules_of(snap, row)->receivers.unseen_names == UnseenNames::es_module;
    return visibility == Visibility::global ||
           (modules && facts.ambient_module(snap.row_def(row)) != analysis::extract::kNone) ||
           (visibility != Visibility::file && (!modules || facts.is_script()));
}

struct Place {
    Row row = 0;
    std::size_t at = 0; // in the rows asked about
};

using Places = std::vector<Place>;

/// Whether two of `places` have what one container cannot have twice. Two in one file are the
/// file's to tell, and are one.
bool apart(const IndexSnapshot& snap, std::span<const Place> places) {
    const auto& t = snap.symbols();
    const auto& rules = rules_of(snap, places.front().row)->reopened;
    if (!rules.apart_by_method && !rules.apart_by_base) {
        return false;
    }
    std::map<std::uint32_t, std::set<Row>> by_file; // each file is gone through once
    for (const Place& place : places) {
        by_file[snap.row_file(place.row)].insert(place.row);
    }
    std::set<std::pair<std::string_view, bool>> methods; // name, static: of the files before
    std::string_view base;
    for (const auto& [file, here] : by_file) {
        const auto& facts = snap.files()[file]->extracted->surface();
        const auto rows = snap.rows_of_file(file);
        std::set<std::pair<std::string_view, bool>> own;
        for (const Row row : rows) {
            if (rules.apart_by_method && analysis::graph::callable(t.kind[row]) &&
                here.contains(t.parent[row])) {
                const auto modifiers = facts.defs.modifiers[snap.row_def(row)];
                own.emplace(t.name(row), (modifiers & modifier::static_) != 0);
            }
        }
        if (std::ranges::any_of(own,
                                [&](const auto& method) { return methods.contains(method); })) {
            return true;
        }
        methods.merge(own);
        const auto& refs = facts.refs;
        for (std::uint32_t i = 0; rules.apart_by_base && i < refs.size(); ++i) {
            if (refs.context[i] != RefContext::inherit ||
                refs.mixed(i) != analysis::extract::Mixin::none ||
                refs.enclosing[i] == analysis::extract::kNone ||
                !here.contains(rows[refs.enclosing[i]])) {
                continue;
            }
            const auto named = facts.str(refs.name[i]);
            if (!base.empty() && named != base) {
                return true;
            }
            base = named;
        }
    }
    return false;
}

} // namespace

bool may_reopen(const IndexSnapshot& snap, Row row) {
    const auto kind = container_kind(snap, row);
    if (!kind) {
        return false; // and no plugin is loaded to say so
    }
    const auto* rules = rules_of(snap, row);
    return rules != nullptr &&
           (std::ranges::find(rules->reopened.kinds, *kind) != rules->reopened.kinds.end() ||
            (facts_of(snap, row).defs.modifiers[snap.row_def(row)] & modifier::partial) != 0);
}

std::vector<std::vector<std::size_t>> reopened(const IndexSnapshot& snap,
                                               const std::vector<Row>& rows) {
    const auto& t = snap.symbols();
    // By language, kind, full name, and whether the code is somebody else's.
    std::map<std::tuple<std::string_view, DefKind, std::uint32_t, bool>, Places> named;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Row row = rows[i];
        if (const auto kind = container_kind(snap, row)) {
            named[{speech(t.language(row)), *kind, t.qname_sid[row],
                   (t.flags[row] & symbol_flags::vendored) != 0}]
                .push_back({row, i});
        }
    }
    std::map<const ReopenedRules*, Packages> packages;
    std::vector<std::vector<std::size_t>> out;
    const auto add = [&](std::span<const Place> places) {
        if (places.size() < 2 || apart(snap, places)) {
            return false;
        }
        auto& at = out.emplace_back();
        std::ranges::transform(places, std::back_inserter(at), &Place::at);
        return true;
    };
    for (auto& [what, places] : named) {
        if (places.size() < 2) {
            continue;
        }
        std::erase_if(places, [&](const Place& place) {
            return !may_reopen(snap, place.row) || !shared(snap, place.row);
        });
        // By package: its root, and the one its files declare where that is part of a name.
        std::map<std::pair<std::string_view, std::string_view>, Places> by_package;
        for (const Place& place : places) {
            const auto& rules = *rules_of(snap, place.row);
            const auto& roots =
                packages.try_emplace(&rules.reopened, snap, rules.reopened).first->second;
            by_package[{roots.of(t.path(place.row)), rules.receivers.directory_package
                                                         ? facts_of(snap, place.row).package
                                                         : std::string_view{}}]
                .push_back(place);
        }
        for (auto& [package, inside] : by_package) {
            if (add(inside)) {
                continue;
            }
            // A test's fake of a class is no place of it; the program's may still be one.
            const auto tests = std::ranges::stable_partition(inside, [&](const Place& place) {
                return (t.flags[place.row] & symbol_flags::test) == 0;
            });
            if (!tests.empty() && tests.size() < inside.size()) {
                add({inside.begin(), tests.begin()});
                add({tests.begin(), tests.end()});
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
