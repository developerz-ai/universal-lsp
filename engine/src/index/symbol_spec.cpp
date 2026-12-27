// Resolve symbol specs and group rows that name one symbol.
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/symbol_key.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/search/query_parse.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/queries.hpp"
#include "index/asked_arity.hpp"
#include "index/method_side.hpp"
#include "index/reopened.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using Segments = std::vector<std::string>;

/// `.` for every qualifier: `::`, Ruby's and Java's `#`, PHP's `\`.
std::string dotted(std::string_view spec) {
    std::string out;
    for (std::size_t i = 0; i < spec.size(); ++i) {
        if (spec.substr(i, 2) == "::") {
            out += '.';
            ++i;
        } else if ((spec[i] == '#' && i != 0) || spec[i] == '\\') {
            out += '.';
        } else {
            out += spec[i];
        }
    }
    return out;
}

Segments split(std::string_view text, char separator) {
    Segments out;
    while (!text.empty()) {
        const auto at = text.find(separator);
        if (at != 0) {
            out.emplace_back(text.substr(0, at));
        }
        text.remove_prefix(at == std::string_view::npos ? text.size() : at + 1);
    }
    return out;
}

/// Best first: higher PageRank, then path, then line.
void rank_rows(const analysis::index::SymbolTable& t, std::vector<Row>& rows) {
    std::sort(rows.begin(), rows.end(), [&](Row a, Row b) {
        return std::make_tuple(-t.pr_score[a], t.path(a), t.start_line[a]) <
               std::make_tuple(-t.pr_score[b], t.path(b), t.start_line[b]);
    });
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
}

/// `Order.Order`, `Wheel::Wheel`: a constructor, called what its type is.
bool constructs(const analysis::index::SymbolTable& t, Row row) {
    const auto name = t.name(row);
    auto around = t.qualified_name(row);
    if (!around.ends_with(name)) {
        return false;
    }
    around.remove_suffix(name.size());
    while (around.ends_with('.') || around.ends_with(':')) {
        around.remove_suffix(1);
    }
    return around.ends_with(name) &&
           (around.size() == name.size() ||
            !analysis::extract::name_byte(around[around.size() - name.size() - 1]));
}

std::vector<Row> by_handle(const IndexSnapshot& snap, std::string_view spec) {
    std::string want;
    for (const char c : spec.substr(1)) {
        want += static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
    }
    return with_handle(snap.symbols(), want);
}

/// A path segment a module's name leaves out: `src/store/mod.rs` is `store`.
bool unnamed(std::string_view segment) {
    constexpr std::array<std::string_view, 10> names{
        "src", "lib", "main", "java", "kotlin", "python", "__init__", "index", "mod", "scala"};
    return std::ranges::find(names, segment) != names.end();
}

bool same_segment(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) {
        return (x == '-' ? '_' : x) == (y == '-' ? '_' : y); // my-crate is my_crate
    });
}

/// How well `qualifiers` name the module of the file at `path`.
enum class Module : std::uint8_t {
    other,
    directory, // Go's and Java's package: the file's own name is not among them
    file,
};

Module module_named(const Segments& qualifiers, std::string_view path) {
    const auto slash = path.rfind('/');
    const auto dot = path.rfind('.');
    if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash + 1)) {
        path = path.substr(0, dot);
    }
    const Segments parts = split(path, '/');
    Module found = Module::file;
    std::size_t left = parts.size();
    for (auto want = qualifiers.rbegin(); want != qualifiers.rend(); ++want) {
        while (left != 0 && !same_segment(parts[left - 1], *want)) {
            if (!unnamed(parts[left - 1])) {
                if (left != parts.size()) {
                    return Module::other;
                }
                found = Module::directory;
            }
            --left;
        }
        if (left == 0) {
            return Module::other;
        }
        --left;
    }
    return found;
}

/// Worst to best, how a qualified spec names a definition.
enum class Fit : std::uint8_t {
    none,
    directory, // `store.New`: New in a file of the directory store
    module,    // `app.Repo`: Repo in app.py
    suffix,    // `Repo.find`: app.Repo.find
    respelled, // `app.Store`: app::Store
    exact,
};

Fit fit(const Segments& spec, const Segments& name, std::string_view path) {
    const std::size_t shared = std::min(spec.size(), name.size());
    if (!std::equal(spec.end() - static_cast<std::ptrdiff_t>(shared), spec.end(),
                    name.end() - static_cast<std::ptrdiff_t>(shared))) {
        return Fit::none;
    }
    if (spec.size() <= name.size()) {
        return spec.size() == name.size() ? Fit::respelled : Fit::suffix;
    }
    Segments qualifiers(spec.begin(), spec.end() - static_cast<std::ptrdiff_t>(shared));
    // Rust names the module it stands in without its name.
    while (!qualifiers.empty() &&
           (qualifiers[0] == "crate" || qualifiers[0] == "self" || qualifiers[0] == "super")) {
        qualifiers.erase(qualifiers.begin());
    }
    switch (module_named(qualifiers, path)) {
    case Module::file:
        return Fit::module;
    case Module::directory:
        return Fit::directory;
    case Module::other:
        break;
    }
    return Fit::none;
}

/// `path` is `file`, or ends in it: `store.py` for `app/store.py`.
bool in_file(std::string_view path, std::string_view file) {
    return path == file || (path.size() > file.size() && path.ends_with(file) &&
                            path[path.size() - file.size() - 1] == '/');
}

struct Spec {
    std::string_view file;
    std::string_view written; // the name part, as typed
};

/// `path:A.b`: the last lone `:` whose prefix is an indexed file, so the longest
/// such path wins (`lib:x.cpp:A.b` over `lib`), or else ends the path of one. A
/// `::` is a qualifier. In `file:::A::b`, the file separator precedes a global `::`.
Spec split_file(const IndexSnapshot& snap, std::string_view spec) {
    Spec exact{{}, spec};
    Spec trailing{{}, spec};
    for (auto colon = spec.find(':'); colon != std::string_view::npos;
         colon = spec.find(':', colon + 1)) {
        const auto prefix = spec.substr(0, colon);
        if (colon > 0 && (spec.substr(colon, 2) != "::" || spec.substr(colon, 3) == ":::")) {
            if (snap.file_index(prefix)) {
                exact = {prefix, spec.substr(colon + 1)};
            } else if (std::ranges::any_of(snap.files(), [&](const auto& record) {
                           return in_file(record->path, prefix);
                       })) {
                trailing = {prefix, spec.substr(colon + 1)};
            }
        } else if (spec.substr(colon, 2) == "::") {
            ++colon;
        }
    }
    return exact.file.empty() ? trailing : exact;
}

} // namespace

std::string symbol_handle(const IndexSnapshot& snap, Row row) {
    return snap.handles().of(snap.symbols(), row);
}

std::string symbol_handle(const IndexSnapshot& snap, std::string_view path, std::string_view key) {
    const auto& t = snap.symbols();
    const auto prefix = static_cast<std::uint32_t>(core::hash128(key).high >> 32U);
    for (const Row r : t.rows_of(path)) {
        if (t.key_prefix[r] == prefix && t.key(r).canonical() == key) {
            return symbol_handle(snap, r);
        }
    }
    return {};
}

std::vector<Row> rows_named(const analysis::index::SymbolTable& t, std::string_view name) {
    std::vector<Row> rows;
    for (Row r = 0; r < t.size(); ++r) {
        if (t.live(r) && (t.name(r) == name || t.qualified_name(r) == name)) {
            rows.push_back(r);
        }
    }
    if (rows.empty()) {
        const auto want = analysis::search::normalize(name);
        for (Row r = 0; r < t.size(); ++r) {
            if (t.live(r) && analysis::search::normalize(t.name(r)) == want) {
                rows.push_back(r);
            }
        }
    }
    rank_rows(t, rows);
    return rows;
}

std::vector<Row> resolve_symbol(const IndexSnapshot& snap, std::string_view spec) {
    const auto& t = snap.symbols();
    std::vector<Row> rows;
    if (spec.starts_with('#')) {
        rows = by_handle(snap, spec);
        rank_rows(t, rows);
        return rows;
    }
    if (const auto asked = arity_written(spec)) {
        rows = resolve_symbol(snap, asked->name);
        keep_arity(snap, asked->count, rows);
        if (!rows.empty()) {
            return rows;
        }
    }
    auto [file, written] = split_file(snap, spec);
    if (const auto token = analysis::search::cpp_special_name(written);
        file.empty() && token && token->spelling == written && !token->file.empty()) {
        return {}; // an explicit file qualifier, but no such indexed file
    }
    const bool whole_path = snap.file_index(file).has_value(); // and not the end of another
    const auto here = [&](Row r) {
        return file.empty() || (whole_path ? t.path(r) == file : in_file(t.path(r), file));
    };
    const bool globally_qualified = written.starts_with("::");
    if (globally_qualified) {
        written.remove_prefix(2);
    }
    if (const auto special = analysis::search::cpp_special_name(written);
        special && special->spelling == written) {
        const auto suffix = "::" + std::string(written);
        bool exact_owner = false;
        for (const Row r : snap.exact(special->leaf)) {
            if (t.language(r) != "cpp" || t.name(r) != special->leaf || !here(r) ||
                analysis::index::in_document(t, r)) {
                continue;
            }
            const auto stored = t.qualified_name(r);
            const bool exact = stored == written;
            if (!exact &&
                (globally_qualified || (!special->owner.empty() && !stored.ends_with(suffix)))) {
                continue;
            }
            if (!special->owner.empty() && exact && !exact_owner) {
                exact_owner = true;
                rows.clear();
            }
            if (exact || !exact_owner) {
                rows.push_back(r);
            }
        }
        rank_rows(t, rows);
        return rows;
    }
    std::string exact(written);
    // Go prints a method as `(*Store).Get`.
    if (const auto star = exact.find("(*"); star != std::string::npos) {
        if (const auto close = exact.find(").", star); close != std::string::npos) {
            exact.erase(close, 1);
            exact.erase(star, 2);
        }
    }
    std::ranges::replace(exact, '#', '.'); // Ruby / Java docs: Class#method
    const std::string qualified = dotted(exact);
    const Segments segments = split(qualified, '.');
    if (segments.empty()) {
        return rows;
    }
    const std::string& name = segments.back();
    const bool is_qualified = globally_qualified || segments.size() > 1;
    // An example in a document is no definition of the program: it is meant where nothing
    // else has the name, and by the document's path.
    const auto example = [&](Row r) {
        return analysis::index::in_document(t, r) &&
               t.kind[r] != analysis::graph::NodeKind::section;
    };
    // What `written` names as a whole, whatever separators that holds.
    const auto as_stored = [&](bool prose) {
        for (const Row r : snap.exact(written)) {
            if (here(r) && !example(r) &&
                (t.kind[r] == analysis::graph::NodeKind::section) == prose &&
                (t.qualified_name(r) == written || (!globally_qualified && t.name(r) == written))) {
                rows.push_back(r);
            }
        }
    };
    if (is_qualified) {
        as_stored(false); // the route `GET /feed.xml/:id`, PHP's namespace `App\Models`
    }
    if (rows.empty()) {
        // The best fit any definition has, and every definition that has it; for a bare
        // name, a case-insensitive match when there is no other.
        struct Found {
            Fit best = Fit::none;
            std::vector<Row> rows;
            std::vector<Row> loose;
        };

        Found program;
        Found documents;
        for (const Row r : snap.exact(name)) {
            if (!here(r)) {
                continue;
            }
            auto& [best, named, loose] = analysis::index::in_document(t, r) ? documents : program;
            if (is_qualified) {
                const auto stored = t.qualified_name(r);
                const Fit f = stored == exact
                                  ? Fit::exact
                                  : fit(segments, split(dotted(stored), '.'), t.path(r));
                if (f == Fit::none || f < best || (globally_qualified && f < Fit::respelled)) {
                    continue;
                }
                if (f > best) {
                    named.clear();
                    best = f;
                }
                named.push_back(r);
            } else if (t.name(r) == name || t.qualified_name(r) == name) {
                named.push_back(r);
            } else if (analysis::search::normalize(t.name(r)) ==
                       analysis::search::normalize(name)) {
                loose.push_back(r);
            }
        }
        for (auto* found : {&program.rows, &documents.rows, &program.loose, &documents.loose}) {
            if (rows.empty()) {
                rows = std::move(*found);
            }
        }
    }
    if (rows.empty() && is_qualified) {
        as_stored(true); // a heading; one that quotes `Repo.find` is no rival of the method
    }
    // Lua's `Shape:area`, Erlang's `lists:map`. Last: a lone `:` is in names of its own.
    // With a `/`, what is before it is a path no file has.
    if (rows.empty() && qualified.find(':') != std::string::npos &&
        qualified.find('/') == std::string::npos) {
        std::string respelled = qualified;
        std::ranges::replace(respelled, ':', '.');
        return resolve_symbol(snap, file.empty() ? respelled : std::string(file) + ":" + respelled);
    }
    keep_side(snap, written, rows);
    rank_rows(t, rows);
    // `Order` is the class before it is the constructor in it, however often that is called.
    std::ranges::stable_partition(rows, [&](Row r) { return !constructs(t, r); });
    return rows;
}

std::vector<std::vector<Row>> named_symbols(const IndexSnapshot& snap, std::string_view spec) {
    const auto rows = resolve_symbol(snap, spec);
    const auto& t = snap.symbols();
    std::vector<std::size_t> first(rows.size());
    std::iota(first.begin(), first.end(), std::size_t{0});
    const auto of = [&](std::size_t i) {
        while (first[i] != i) {
            i = first[i];
        }
        return i;
    };
    const auto join = [&](std::size_t a, std::size_t b) {
        const auto [low, high] = std::minmax({of(a), of(b)});
        first[high] = low;
    };
    std::map<std::uint32_t, std::size_t> by_entity;
    std::map<std::pair<std::uint32_t, std::string_view>, std::size_t> by_name; // file, name
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto node = snap.graph().canonical(snap.row_node(rows[i]));
        join(i, by_entity.try_emplace(node, i).first->second);
        if (const auto special = analysis::search::cpp_special_name(t.name(rows[i]));
            special && special->leaf == t.name(rows[i]) && t.language(rows[i]) == "cpp") {
            continue; // same name and file do not prove the same overload
        }
        const std::pair key{snap.row_file(rows[i]), t.qualified_name(rows[i])};
        join(i, by_name.try_emplace(key, i).first->second);
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Row type = t.parent[rows[i]];
        if (type == analysis::index::SymbolTable::kNoRow || t.name(type) != t.name(rows[i])) {
            continue; // `Order.Order`, a constructor, is what `Order` names as well
        }
        if (const auto it = by_name.find({snap.row_file(type), t.qualified_name(type)});
            it != by_name.end()) {
            join(i, it->second);
        }
    }
    if (!spec.starts_with('#')) { // two that share a handle are two, whatever they are
        for (const auto& places : reopened(snap, rows)) {
            for (const std::size_t place : places) {
                join(places.front(), place);
            }
        }
    }
    std::vector<std::vector<Row>> symbols;
    std::map<std::size_t, std::size_t> place;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto [at, added] = place.try_emplace(of(i), symbols.size());
        if (added) {
            symbols.emplace_back();
        }
        symbols[at->second].push_back(rows[i]);
    }
    for (auto& symbol : symbols) { // a class that a test opens too is the program's
        std::ranges::stable_partition(
            symbol, [&](Row r) { return (t.flags[r] & analysis::index::symbol_flags::test) == 0; });
    }
    return symbols;
}

std::vector<Row> whole_symbol(const IndexSnapshot& snap, std::vector<Row> symbol) {
    const auto& t = snap.symbols();
    const auto known = std::ranges::find_if(symbol, [&](Row r) {
        const auto kind = analysis::graph::def_kind(t.kind[r]);
        return kind && analysis::extract::owns_members(*kind);
    });
    if (known == symbol.end()) {
        return symbol;
    }
    std::vector<Row> called;
    std::ranges::copy_if(snap.exact(t.name(*known)), std::back_inserter(called),
                         [&](Row r) { return t.qname_sid[r] == t.qname_sid[*known]; });
    rank_rows(t, called);
    for (const auto& places : reopened(snap, called)) {
        if (std::ranges::none_of(places, [&](std::size_t at) { return called[at] == *known; })) {
            continue;
        }
        const std::set<Row> named(symbol.begin(), symbol.end());
        for (const bool test : {false, true}) {
            for (const std::size_t at : places) {
                const Row row = called[at];
                if (((t.flags[row] & analysis::index::symbol_flags::test) != 0) == test &&
                    !named.contains(row)) {
                    symbol.push_back(row);
                }
            }
        }
        break;
    }
    return symbol;
}

std::vector<Row> places_of(const IndexSnapshot& snap, const std::vector<Row>& symbol) {
    std::vector<Row> out;
    if (symbol.size() > 1) {
        std::ranges::copy_if(symbol, std::back_inserter(out),
                             [&](Row row) { return may_reopen(snap, row); });
    }
    return out.size() > 1 ? out : std::vector<Row>{};
}

std::vector<std::uint32_t> nodes_of(const IndexSnapshot& snap, std::span<const Row> rows) {
    std::vector<std::uint32_t> out;
    out.reserve(rows.size());
    std::ranges::transform(rows, std::back_inserter(out),
                           [&](Row row) { return snap.row_node(row); });
    return out;
}

} // namespace ulsp::indexer
