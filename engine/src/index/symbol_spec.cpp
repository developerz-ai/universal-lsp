// Which symbols a spec names: a `#handle`, a name, a qualified name in any
// language's spelling, the end of one, or one led by the module it stands in; and
// which of the rows it names are one symbol.
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/operator_names.hpp"
#include "analysis/extract/symbol_key.hpp"
#include "analysis/index/beside_code.hpp"
#include "analysis/search/query_parse.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/queries.hpp"
#include "index/asked_arity.hpp"
#include "index/method_side.hpp"
#include "index/reopened.hpp"
#include "index/spec_fit.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <iterator>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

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

/// `operator<`, `~Till`: its signs are what tells it from another.
bool named_by_signs(std::string_view name) {
    const auto asked = analysis::extract::asked_operator(name);
    return asked && asked->size == name.size() && !asked->maybe_words;
}

/// A name without its case and separators; "" for one of signs. What is no ASCII is neither:
/// `größe` is not `grüße`.
std::string loose(std::string_view name) {
    std::string out;
    for (const char c : named_by_signs(name) ? std::string_view() : name) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x80U || std::isalnum(byte) != 0) {
            out += static_cast<char>(std::tolower(byte));
        }
    }
    return out;
}

/// `orderTotal` where `order_total` is asked: the same but for case and separators.
bool loosely_named(std::string_view name, std::string_view asked) {
    const auto want = loose(asked);
    return !want.empty() && loose(name) == want;
}

std::vector<Row> by_handle(const IndexSnapshot& snap, std::string_view spec) {
    std::string want;
    for (const char c : spec.substr(1)) {
        want += static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
    }
    return with_handle(snap.symbols(), want);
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
            if (t.live(r) && analysis::search::normalize(t.name(r)) == want &&
                loosely_named(t.name(r), name)) {
                rows.push_back(r);
            }
        }
    }
    rank_rows(t, rows);
    return rows;
}

namespace {

/// The definitions that are the operator, the conversion or the destructor `asked`, in the owner
/// it names. An example in a document is meant where nothing else is.
std::vector<Row> resolve_operator(const IndexSnapshot& snap,
                                  const analysis::extract::AskedOperator& asked,
                                  const std::function<bool(Row)>& here, bool full) {
    using analysis::extract::operator_key;
    const auto& t = snap.symbols();
    const auto key = operator_key(asked.name);
    auto spec = split(dotted(asked.owner), '.');
    spec.emplace_back(key);
    std::vector<Row> called;
    for (const auto& lookup : analysis::extract::operator_lookups(asked.name)) {
        std::ranges::copy_if(snap.exact(lookup), std::back_inserter(called),
                             [&](Row r) { return operator_key(t.name(r)) == key && here(r); });
    }
    std::vector<Row> rows;
    for (const bool document : {false, true}) {
        if (!rows.empty()) {
            break;
        }
        Fit best = Fit::none;
        for (const Row r : called) {
            auto owner = t.qualified_name(r);
            owner.remove_suffix(t.name(r).size());
            auto segments = split(dotted(owner), '.');
            segments.emplace_back(key);
            const Fit f = asked.owner.empty() ? Fit::exact : fit(spec, segments, t.path(r));
            if (analysis::index::in_document(t, r) != document || f == Fit::none || f < best ||
                (full && f < Fit::respelled) || (asked.rooted && segments.size() != spec.size())) {
                continue;
            }
            if (f > best) {
                rows.clear();
                best = f;
            }
            rows.push_back(r);
        }
    }
    // `operator==` is C++'s before it is the `==` of C#.
    const bool spelled = std::ranges::any_of(rows, [&](Row r) { return t.name(r) == asked.name; });
    std::erase_if(rows, [&](Row r) { return spelled && t.name(r) != asked.name; });
    return rows;
}

std::vector<Row> resolve_spec(const IndexSnapshot& snap, std::string_view spec, Spelling spelling,
                              bool full) {
    const auto& t = snap.symbols();
    std::vector<Row> rows;
    if (spec.starts_with('#')) {
        rows = by_handle(snap, spec);
        rank_rows(t, rows);
        return rows;
    }
    if (const auto asked = arity_written(spec)) {
        rows = resolve_spec(snap, asked->name, spelling, full);
        keep_arity(snap, asked->count, rows);
        if (full || !rows.empty()) {
            return rows;
        }
    }
    auto [file, written] = split_file(snap, spec);
    const bool whole_path = snap.file_index(file).has_value(); // and not the end of another
    const auto here = [&](Row r) {
        return file.empty() || (whole_path ? t.path(r) == file : in_file(t.path(r), file));
    };
    if (const auto asked = analysis::extract::asked_operator(written);
        asked && asked->size == written.size()) {
        rows = resolve_operator(snap, *asked, here, full);
        if (!rows.empty()) {
            keep_side(snap, written, rows);
            rank_rows(t, rows);
            return rows;
        }
        if (full && !asked->owner.empty()) {
            return rows;
        }
    }
    const bool globally_qualified = written.starts_with("::");
    if (globally_qualified) {
        written.remove_prefix(2);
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
    const auto normalized = [full](std::string_view name) {
        auto out = dotted(name);
        if (full && out.find('/') == out.npos) {
            std::ranges::replace(out, ':', '.');
        }
        return out;
    };
    const std::string qualified = normalized(exact);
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
                (t.qualified_name(r) == written ||
                 (!full && !globally_qualified && t.name(r) == written))) {
                rows.push_back(r);
            }
        }
    };
    if (is_qualified && !full) {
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
                const auto stored_name = normalized(stored);
                const Fit f = stored == exact ? Fit::exact
                              : full ? (qualified == stored_name ? Fit::respelled : Fit::none)
                                     : fit(segments, split(stored_name, '.'), t.path(r));
                if (f == Fit::none || (!full && f < best) ||
                    ((full || globally_qualified) && f < Fit::respelled)) {
                    continue;
                }
                if (!full && f > best) {
                    named.clear();
                    best = f;
                }
                named.push_back(r);
            } else if (t.name(r) == name || t.qualified_name(r) == name) {
                named.push_back(r);
            } else if (spelling == Spelling::forgiven && loosely_named(t.name(r), name)) {
                loose.push_back(r);
            }
        }
        for (auto* found : {&program.rows, &documents.rows, &program.loose, &documents.loose}) {
            if (rows.empty()) {
                rows = std::move(*found);
            }
        }
    }
    if (full && is_qualified) {
        as_stored(false);
    }
    if (rows.empty() && is_qualified) {
        as_stored(true); // a heading; one that quotes `Repo.find` is no rival of the method
    }
    // Lua's `Shape:area`, Erlang's `lists:map`. Last: a lone `:` is in names of its own.
    // With a `/`, what is before it is a path no file has.
    if (!full && rows.empty() && qualified.find(':') != std::string::npos &&
        qualified.find('/') == std::string::npos) {
        std::string respelled = qualified;
        std::ranges::replace(respelled, ':', '.');
        return resolve_spec(snap, file.empty() ? respelled : std::string(file) + ":" + respelled,
                            spelling, full);
    }
    keep_side(snap, written, rows);
    rank_rows(t, rows);
    // `Order` is the class before it is the constructor in it, however often that is called.
    std::ranges::stable_partition(rows, [&](Row r) { return !constructs(t, r); });
    return rows;
}

std::vector<std::vector<Row>> group_symbols(const IndexSnapshot& snap, std::string_view spec,
                                            Spelling spelling, bool full) {
    const auto rows = resolve_spec(snap, spec, spelling, full);
    const auto& t = snap.symbols();
    // For each row the first one it is the same symbol as, itself when there is none.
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

} // namespace

std::vector<Row> resolve_symbol(const IndexSnapshot& snap, std::string_view spec,
                                Spelling spelling) {
    return resolve_spec(snap, spec, spelling, false);
}

std::vector<std::vector<Row>> named_symbols(const IndexSnapshot& snap, std::string_view spec,
                                            Spelling spelling) {
    return group_symbols(snap, spec, spelling, false);
}

std::vector<std::vector<Row>> exactly_qualified_symbols(const IndexSnapshot& snap,
                                                        std::string_view spec) {
    return group_symbols(snap, spec, Spelling::exact, true);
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
