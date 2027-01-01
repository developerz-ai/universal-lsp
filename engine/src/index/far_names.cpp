#include "index/far_names.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "index/name_subject.hpp"
#include "index/named_files.hpp"
#include "index/reopened.hpp"
#include "index/seen_packages.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <initializer_list>
#include <limits>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::names_type;
using analysis::extract::Visibility;
using analysis::index::SymbolTable;
namespace modifier = analysis::extract::modifier;

namespace {

constexpr FarNames::Span kWhole{0, std::numeric_limits<std::uint32_t>::max()};

bool one_of(std::string_view language, std::initializer_list<std::string_view> languages) {
    return std::ranges::find(languages, language) != languages.end();
}

bool holds(const FarNames::Span& span, std::uint32_t at) {
    return at >= span.begin && at < span.end;
}

bool inside(const FarNames::Span& inner, const FarNames::Span& outer) {
    return inner != outer && outer.begin <= inner.begin && inner.end <= outer.end;
}

/// Whether a member of a scope hides one of the same name of the scope around, whatever the two
/// take: a call is looked up by its name first.
bool hides_by_name(std::string_view language) {
    return speech(language) == speech("c") || one_of(language, {"java", "csharp", "scala"});
}

/// Whether what other files of its package have at their top is nearer to a file than what it takes
/// from another package by a star. In Scala it is farther.
bool packages_win(std::string_view language) {
    return one_of(language, {"java", "kotlin"});
}

/// Whether an import that binds no name takes all that the file has, or the namespace.
bool takes_all(std::string_view language) {
    return speech(language) == speech("c") ||
           one_of(language, {"csharp", "dart", "elixir", "php", "ruby", "solidity"});
}

bool ends_in_a_star(std::string_view spec) {
    return spec.ends_with('*') || spec.ends_with("._");
}

/// `shop` of `shop.*`, `shop._` and `crate::shop::*`.
std::string_view without_star(std::string_view spec) {
    spec.remove_suffix(ends_in_a_star(spec) ? 1 : 0);
    while (spec.ends_with('.') || spec.ends_with(':')) {
        spec.remove_suffix(1);
    }
    return spec;
}

/// Whether some import of `facts` takes all of one of `paths`, or of the namespace or the package
/// `space`.
bool takes(const FileFacts& facts, const std::vector<std::string_view>& paths,
           std::string_view space) {
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto spec = facts.str(imports.spec[i]);
        bool all =
            ends_in_a_star(spec) || (imports.bound_count[i] == 0 && takes_all(facts.language));
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto bound = facts.str(imports.bound_names[imports.first_bound[i] + k]);
            all = all || bound == "*" || bound == ".";
        }
        const auto said = without_star(spec);
        if (all && ((!space.empty() && said == space) ||
                    std::ranges::any_of(
                        paths, [&](std::string_view path) { return spec_names(said, path); }))) {
            return true;
        }
    }
    return false;
}

} // namespace

FarNames::FarNames(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                   std::string_view name)
    : snap_(snap), name_(name), scopes_(snap) {
    const auto& t = snap.symbols();
    std::set<Row> known;
    for (const auto node : nodes) {
        for (const auto twin : snap.graph().entity(node)) {
            const Row row = snap.graph().ref(twin).row;
            if (!known.insert(row).second) {
                continue;
            }
            rows_.push_back(row);
            if (const Row in = container_of(snap, row); in != SymbolTable::kNoRow) {
                own_.insert(scopes_.key(in));
            }
        }
    }
    for (const Row row : snap.exact(name)) {
        if (t.name(row) != name || snap.row_node(row) == kNoIndex ||
            speech(t.language(row)) != speech(t.language(rows_.front()))) {
            continue;
        }
        const Row in = container_of(snap, row);
        const auto& defs = facts_of(row).defs;
        const auto def = snap.row_def(row);
        if (in == SymbolTable::kNoRow) {
            const bool shut = defs.visibility[def] == Visibility::file ||
                              defs.visibility[def] == Visibility::private_; // `private fun`
            if (defs.parent[def] == analysis::extract::kNone && !shut &&
                (defs.modifiers[def] & modifier::receiver) == 0 && packages_win(t.language(row))) {
                tops_.push_back(row);
            }
        } else {
            named_[scopes_.key(in)].push_back(
                {row, in, names_type(facts_of(in).defs.kind[snap.row_def(in)])});
        }
    }
}

const FileFacts& FarNames::facts_of(Row row) const {
    return snap_.files()[snap_.row_file(row)]->extracted->surface();
}

bool FarNames::implicit_self(std::string_view language) const {
    const auto* known = snap_.languages().find(language);
    return known != nullptr && known->rules().receivers.implicit_self;
}

bool FarNames::joined(Row a, Row b) {
    if (a == b || a == SymbolTable::kNoRow || b == SymbolTable::kNoRow ||
        snap_.row_file(a) == snap_.row_file(b)) {
        return true;
    }
    const auto [known, fresh] = joined_.try_emplace({a, b}, false);
    if (fresh) {
        const auto& t = snap_.symbols();
        known->second = speech(t.language(a)) == speech("c") ? takes(facts_of(b), {t.path(a)}, {})
                                                             : !reopened(snap_, {a, b}).empty();
    }
    return known->second;
}

bool FarNames::has_symbol(const TypeScopes::Around& scope) {
    if (own_.contains(scope.key)) {
        return true;
    }
    const auto& g = snap_.graph();
    return scope.type &&
           std::ranges::any_of(
               scopes_.above(g.canonical(snap_.row_node(scope.row))),
               [&](const auto& base) { return own_.contains(scopes_.key(g.ref(base.first).row)); });
}

std::optional<FarNames::Member> FarNames::in_scope(const TypeScopes::Around& scope,
                                                   std::uint32_t file, std::uint32_t at,
                                                   bool members, bool own) {
    const auto& t = snap_.symbols();
    std::optional<Member> out;
    const auto take = [&](const Named& each, bool proven) {
        const auto side = side_by_side(defined(rows_.front()), defined(each.row));
        const bool hides =
            side == SideBySide::hidden || (!own && hides_by_name(t.language(each.row)));
        if (side != SideBySide::apart && (!out || (proven && hides && !out->one))) {
            out = Member{.row = each.row, .within = scope.within, .one = proven && hides};
        }
    };
    const auto visibility = [&](Row row) {
        return facts_of(row).defs.visibility[snap_.row_def(row)];
    };
    if (const auto here = named_.find(scope.key); here != named_.end()) {
        for (const Named& each : here->second) {
            const auto& defs = facts_of(each.in).defs;
            const bool same = snap_.row_file(each.row) == file;
            // The scopes of the text tell of those (index/declared_names.hpp).
            const bool told = same && snap_.row_file(each.in) == file &&
                              holds(defs.range[snap_.row_def(each.in)].bytes, at);
            const bool shut = (!same && visibility(each.row) == Visibility::file) ||
                              (is_script(t.language(each.row)) &&
                               (facts_of(each.row).defs.modifiers[snap_.row_def(each.row)] &
                                modifier::exported) == 0);
            if (!told && !shut && (members || !each.of_type)) {
                take(each, joined(each.in, scope.row));
            }
        }
    }
    if (!members || !scope.type) {
        return out;
    }
    const auto& g = snap_.graph();
    for (const auto& [base, proven] : scopes_.above(g.canonical(snap_.row_node(scope.row)))) {
        const auto there = named_.find(scopes_.key(g.ref(base).row));
        if (there == named_.end()) {
            continue;
        }
        for (const Named& each : there->second) {
            if (visibility(each.row) != Visibility::private_ ||
                !enforces_private(t.language(each.row))) {
                take(each, proven);
            }
        }
    }
    return out;
}

std::optional<FarNames::Member> FarNames::member_at(std::uint32_t file, const FileFacts& facts,
                                                    std::uint32_t at) {
    if (named_.empty() && tops_.empty()) {
        return std::nullopt;
    }
    const bool members = implicit_self(facts.language);
    for (const auto& scope : scopes_.around(file, facts, at)) {
        const bool own = has_symbol(scope);
        auto found = in_scope(scope, file, at, members, own);
        if (found || own) {
            return found;
        }
    }
    return in_package(file, facts);
}

std::optional<FarNames::Member> FarNames::in_package(std::uint32_t file, const FileFacts& facts) {
    const auto& t = snap_.symbols();
    const auto beside = [&](Row row) {
        return facts_of(row).package == facts.package
                   ? seen_in_package(snap_.files()[file]->path, t.path(row), facts.language,
                                     snap_.languages())
                   : InPackage::unseen;
    };
    if (tops_.empty() || !packages_win(facts.language)) {
        return std::nullopt;
    }
    const auto [known, fresh] = of_package_.try_emplace(file);
    if (!fresh || beside(rows_.front()) == InPackage::seen) {
        return known->second; // of its own package index/taken_beside.hpp tells
    }
    std::optional<Member>& found = known->second;
    for (const Row row : tops_) {
        // No code of Java calls a function of Kotlin by its bare name.
        const bool meant = t.language(row) == facts.language ||
                           names_type(facts_of(row).defs.kind[snap_.row_def(row)]);
        const auto side = side_by_side(defined(rows_.front()), defined(row));
        const auto where = meant && side != SideBySide::apart && snap_.row_file(row) != file
                               ? beside(row)
                               : InPackage::unseen;
        const bool one = side == SideBySide::hidden && where != InPackage::elsewhere;
        if (where != InPackage::unseen && (!found || (one && !found->one))) {
            found = Member{.row = row, .within = kWhole, .one = one, .of_package = true};
        }
    }
    return found;
}

bool FarNames::may_be_inherited(std::uint32_t file, const FileFacts& facts, std::uint32_t at,
                                const Span& within) {
    return implicit_self(facts.language) &&
           std::ranges::any_of(scopes_.around(file, facts, at), [&](const auto& scope) {
               return scope.type && inside(scope.within, within) &&
                      scopes_.open_ended(snap_.graph().canonical(snap_.row_node(scope.row)));
           });
}

FarNames::Regions FarNames::regions() {
    Regions out;
    for (const Row row : rows_) {
        const auto& facts = facts_of(row);
        const auto def = snap_.row_def(row);
        const auto kind = facts.defs.kind[def];
        const auto around = facts.defs.parent[def];
        const Row in = container_of(snap_, row);
        const bool behind =
            in == SymbolTable::kNoRow &&
            (((kind == DefKind::method || kind == DefKind::field) &&
              !analysis::extract::free_method(facts, def)) ||
             (facts.defs.modifiers[def] & modifier::receiver) != 0); // of a type nobody knows
        if (behind || !analysis::extract::given_alone(facts, def).empty()) {
            continue; // no bare name means it
        }
        auto& here = out[snap_.row_file(row)];
        if (const auto seen = analysis::extract::seen_within(facts, def); !seen.empty()) {
            here.push_back({seen});
        } else if (in != SymbolTable::kNoRow) {
            add_members(row, in, out);
        } else if (around != analysis::extract::kNone) {
            here.push_back({facts.defs.range[around].bytes});
        } else {
            here.push_back({kWhole});
            add_files(row, out);
        }
    }
    return out;
}

void FarNames::add_members(Row row, Row in, Regions& out) {
    const auto& t = snap_.symbols();
    const bool type = names_type(facts_of(in).defs.kind[snap_.row_def(in)]);
    if (type && !implicit_self(t.language(row))) {
        return; // it stands behind something
    }
    const auto modifiers = facts_of(row).defs.modifiers[snap_.row_def(row)];
    if (is_script(t.language(row)) && (modifiers & modifier::exported) == 0) {
        out[snap_.row_file(in)].push_back({facts_of(in).defs.range[snap_.row_def(in)].bytes});
        return; // the other places that open the namespace see what it exports
    }
    const bool proven = t.language(row) != "kotlin" || (modifiers & modifier::receiver) == 0;
    add_openings(in, proven, out);
    const bool handed_down =
        facts_of(row).defs.visibility[snap_.row_def(row)] != Visibility::private_ ||
        !enforces_private(t.language(row));
    if ((type && handed_down) || t.language(in) == "ruby") { // a module: its methods are taken
        const auto& g = snap_.graph();
        for (const auto node : scopes_.below(g.canonical(snap_.row_node(in)))) {
            add_openings(g.ref(node).row, proven, out);
        }
    }
    if (!type) {
        add_files(row, out); // `using Shop;`
    }
}

void FarNames::add_openings(Row in, bool proven, Regions& out) {
    const auto& t = snap_.symbols();
    const auto whole = [&](Row row) {
        const auto file = snap_.row_file(row);
        out[file].push_back({facts_of(row).defs.range[snap_.row_def(row)].bytes, proven});
    };
    const auto key = scopes_.key(in);
    for (const Row other : snap_.exact(t.name(in))) {
        if (other == in ||
            (snap_.row_node(other) != kNoIndex &&
             analysis::extract::owns_members(facts_of(other).defs.kind[snap_.row_def(other)]) &&
             scopes_.key(other) == key && joined(in, other))) {
            whole(other);
        }
    }
    if (t.language(in) != "cpp") {
        return;
    }
    for (const Row member : snap_.rows_of_file(snap_.row_file(in))) { // `int Till::load() {}`
        if (t.parent[member] != in || snap_.row_node(member) == kNoIndex) {
            continue;
        }
        for (const auto twin : snap_.graph().entity(snap_.row_node(member))) {
            if (const Row row = snap_.graph().ref(twin).row; t.parent[row] != in) {
                whole(row);
            }
        }
    }
}

void FarNames::add_files(Row row, Regions& out) const {
    const auto& t = snap_.symbols();
    const auto language = t.language(row);
    const auto& facts = facts_of(row);
    const auto def = snap_.row_def(row);
    const auto visibility = facts.defs.visibility[def];
    const Row in = container_of(snap_, row);
    if (is_script(language) || visibility == Visibility::file ||
        (visibility == Visibility::private_ &&
         (enforces_private(language) || language == "elixir")) ||
        (in != SymbolTable::kNoRow && !one_of(language, {"csharp", "elixir"}))) {
        return;
    }
    std::vector<std::string_view> paths;
    for (const auto twin : snap_.graph().entity(snap_.row_node(row))) {
        const std::string_view path = t.path(snap_.graph().ref(twin).row);
        const auto directory = directory_of(path);
        paths.push_back(language == "go" ? directory.substr(0, directory.rfind('/')) : path);
    }
    const auto space =
        in == SymbolTable::kNoRow ? std::string_view(facts.package) : t.qualified_name(in);
    // A function of Kotlin has another name in Java, and a type has not.
    const bool shared =
        speech(language) == speech("c") || names_type(facts.defs.kind[def]) || language == "ruby";
    for (std::uint32_t file = 0; file < snap_.files().size(); ++file) {
        const auto& record = *snap_.files()[file];
        if (file == snap_.row_file(row) || record.is_config() ||
            !(record.language() == language ||
              (shared && speech(record.language()) == speech(language))) ||
            !analysis::extract::may_have(record.extracted->beside().words, name_)) {
            continue;
        }
        const auto& there = record.extracted->surface();
        const auto where =
            in == SymbolTable::kNoRow && shares_packages(language) && there.package == facts.package
                ? seen_in_package(record.path, t.path(row), record.language(), snap_.languages())
                : InPackage::unseen;
        const bool beside = where == InPackage::seen || where == InPackage::nearest;
        // The top of a file of Ruby is everybody's.
        if (language == "ruby" || beside || takes(there, paths, space)) {
            // `require Shop` of Elixir takes nothing, and reads as `import Shop` does.
            out[file].push_back({kWhole, language != "elixir"});
        }
    }
}

} // namespace ulsp::indexer
