#include "lsp/unsaved.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/code_words.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::RefContext;
using analysis::extract::Span;
using analysis::extract::StrRef;
using analysis::extract::to_string;
using Names = std::set<std::string_view>;

std::string joined(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (const auto part : parts) {
        out.append(part).push_back('\n');
    }
    return out;
}

/// The names that the code of `facts` writes, or goes by without writing them.
Names names_used(const FileFacts& facts) {
    Names out;
    const auto add = [&](StrRef ref) {
        const auto text = facts.str(ref);
        out.insert(text); // Ruby's `open?`
        for (std::size_t at = 0, end = 0; at < text.size(); at = end + 1) {
            for (end = at; end < text.size() && analysis::extract::name_byte(text[end]);) {
                ++end;
            }
            out.insert(text.substr(at, end - at));
        }
    };
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] != RefContext::import) {
            add(facts.refs.name[r]);
            add(facts.refs.receiver[r]);
            add(facts.refs.receiver_type[r]);
        }
    }
    std::ranges::for_each(facts.bindings.type, add);
    std::ranges::for_each(facts.defs.type, add);
    out.erase(std::string_view{});
    return out;
}

/// The function whose call runs the code at `at`, which is in definition `def`; kNone: that runs
/// with the file, as the body of a class does, and the default of a parameter.
std::uint32_t run_by(const FileFacts& facts, std::uint32_t at, std::uint32_t def) {
    while (def != kNone && (!analysis::extract::callable(facts.defs.kind[def]) ||
                            at < facts.defs.signature[def].end)) {
        def = facts.defs.parent[def];
    }
    return def;
}

/// A statement that says what a name of the file is: an import, or a definition.
struct Binder {
    std::string_view name; // "*": whatever the module has
    std::string said;
    std::uint32_t begin = 0;
    std::uint32_t runs = kNone; // run_by() of where it stands
    Span seen{};                // by the code there alone; empty: by all of the file
    bool member = false;        // of a type, in which one of a name takes no other's place
};

/// In the order of the text.
std::vector<Binder> binders(const FileFacts& facts) {
    std::vector<Binder> out;
    const auto& im = facts.imports;
    const auto& defs = facts.defs;
    out.reserve(im.bound_names.size() + defs.size());
    const auto full_name = [&](std::uint32_t def) {
        return def == kNone ? std::string_view{} : facts.str(defs.qualified_name[def]);
    };
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            const auto name = facts.str(im.bound_names[k]);
            const auto seen = im.bound_visible[k];
            const auto in = seen.empty() ? kNone : enclosing_def(facts, seen.begin);
            // `import store.tills` binds `store`; Python's `*` and Go's `.` any name at all.
            out.push_back(
                {.name = name == "." ? "*" : name.substr(0, name.find('.')),
                 .said = joined({facts.str(im.spec[i]), name, facts.str(im.exported_names[k]),
                                 std::to_string(im.conditional[i]), full_name(in)}),
                 .begin = im.range[i].bytes.begin,
                 .runs = run_by(facts, im.range[i].bytes.begin, in),
                 .seen = seen});
        }
    }
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto up = defs.parent[d];
        const auto kind = defs.kind[d];
        out.push_back({.name = facts.str(defs.name[d]),
                       .said = joined({full_name(d), to_string(kind), facts.str(defs.type[d]),
                                       facts.called_with(d), facts.receiver_of(d)}),
                       .begin = defs.range[d].bytes.begin,
                       .runs = run_by(facts, defs.range[d].bytes.begin, up),
                       .seen = analysis::extract::seen_within(facts, d),
                       .member = kind == DefKind::method || kind == DefKind::field ||
                                 (up != kNone && analysis::extract::names_type(defs.kind[up]))});
    }
    std::ranges::stable_sort(out, {}, &Binder::begin);
    return out;
}

/// Where a file has its names from.
struct Said {
    std::vector<std::string> of_names;
    std::set<std::string_view> whole; // the modules it takes with all that they have
};

/// Of the names in `used`, and of the bases of the definitions called one of `known` in full.
Said said_by(const FileFacts& facts, const Names& used, const Names& known) {
    Said out;
    const auto say = [&](std::initializer_list<std::string_view> parts) {
        out.of_names.push_back(joined(parts));
    };
    const auto full_name = [&](std::uint32_t def) {
        return def == kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[def]);
    };
    say({facts.package});
    // What sorts the imports changes nothing: of each name alone the order counts.
    std::map<std::string_view, std::size_t> above;
    for (const Binder& each : binders(facts)) {
        if (each.member && used.contains(each.name)) {
            say({each.said});
        } else if (each.name == "*" || used.contains(each.name)) {
            say({each.said, std::to_string(above[each.name]++), std::to_string(above["*"])});
        }
    }
    std::ranges::sort(out.of_names);
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (im.bound_count[i] == 0) {
            out.whole.insert(facts.str(im.spec[i]));
        }
    }
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto of = facts.refs.enclosing[r];
        if (facts.refs.context[r] == RefContext::inherit &&
            (of == kNone || known.contains(full_name(of)))) {
            say({full_name(of), facts.str(facts.refs.receiver[r]), facts.str(facts.refs.name[r])});
        }
    }
    const auto& aliases = *facts.namespace_aliases;
    for (std::size_t a = 0; a < aliases.size(); ++a) {
        if (used.contains(facts.str(aliases.name[a]))) {
            say({facts.str(aliases.name[a]), facts.str(aliases.target[a])});
        }
    }
    for (const auto path : facts.cpp->usings.path) { // `using shop::open;`
        say({facts.str(path)});
    }
    return out;
}

/// The ways in which a file writes a name.
class Looks {
public:
    explicit Looks(const FileFacts& facts) : facts_(facts), binders_(binders(facts)) {
        for (std::uint32_t b = 0; b < facts.bindings.size(); ++b) {
            bindings_[facts.str(facts.bindings.name[b])].push_back(b);
        }
        for (const Binder& each : binders_) {
            if (!each.member) {
                bound_[each.name].push_back(&each);
            }
        }
    }

    /// `visit(ref, look)` for each reference that writes `name`, but for those that do not say what
    /// they are called on: `rows[0].open()`.
    template <class Visit>
    void each(std::string_view name, const Visit& visit) const {
        const auto& refs = facts_.refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            const bool untold =
                facts_.str(refs.receiver[r]) == "?" && refs.receiver_type[r].length == 0;
            if (facts_.written(r) == name && refs.keyword_owner(r) == nullptr && !untold) {
                visit(r, of(r));
            }
        }
    }

private:
    std::string of(std::uint32_t ref) const {
        const auto& refs = facts_.refs;
        const auto& defs = facts_.defs;
        const auto in = refs.enclosing[ref];
        const auto receiver = facts_.str(refs.receiver[ref]);
        const auto first = receiver.empty() ? facts_.written(ref) : receiver;
        return joined(
            {in == kNone ? "" : facts_.str(defs.qualified_name[in]),
             in == kNone ? "" : to_string(defs.kind[in]),
             std::to_string(in == kNone ? 0 : defs.ordinal[in]), to_string(refs.context[ref]),
             receiver, std::to_string(refs.receiver_is_path[ref]),
             facts_.str(refs.receiver_type[ref]),
             std::to_string(static_cast<unsigned>(refs.receiver_via[ref])),
             std::to_string(refs.mixin[ref]),
             std::to_string(facts_.arity->passes(ref).value_or(UINT8_MAX)), held(first, ref),
             bound(first, ref), blocks_around(refs.range[ref].bytes.begin)});
    }

    /// The type of variable `name` where `ref` stands.
    std::string_view held(std::string_view name, std::uint32_t ref) const {
        const auto rows = bindings_.find(name);
        if (rows == bindings_.end()) {
            return {};
        }
        const auto seen = facts_.binding_at(rows->second, facts_.refs.enclosing[ref],
                                            facts_.refs.range[ref].bytes.begin);
        return seen.row       ? facts_.str(facts_.bindings.type[*seen.row])
               : seen.visible ? "?"
                              : std::string_view{};
    }

    /// Which statements say what the first name of `path` is where `ref` stands, and which of them
    /// have run by then: Python's `f()` between `from a import f` and `from b import f` is a's.
    std::string bound(std::string_view path, std::uint32_t ref) const {
        const auto end = std::ranges::find_if_not(path, analysis::extract::name_byte);
        const auto at = facts_.refs.range[ref].bytes.begin;
        const auto runs = run_by(facts_, at, facts_.refs.enclosing[ref]);
        std::string out;
        for (const auto name : {std::string_view(path.begin(), end), std::string_view("*")}) {
            const auto found = bound_.find(name);
            for (std::size_t i = 0; found != bound_.end() && i < found->second.size(); ++i) {
                const Binder& each = *found->second[i];
                if (each.seen.empty() || (each.seen.begin <= at && at < each.seen.end)) {
                    out += std::to_string(i);
                    out += each.runs == runs && each.begin < at ? '<' : ' ';
                }
            }
            out += ';';
        }
        return out;
    }

    /// What the blocks around `at` run on: Kotlin's `with(till) { open() }`. In C++ the namespaces
    /// that are used there.
    std::string blocks_around(std::uint32_t at) const {
        std::string out;
        const auto begin = [](const analysis::extract::Range& range) { return range.bytes.begin; };
        const auto& blocks = *facts_.namespace_directives;
        const auto& refs = facts_.refs;
        for (std::size_t b = 0; b < blocks.size(); ++b) {
            if (at < blocks.scope[b].begin || at >= blocks.scope[b].end) {
                continue;
            }
            out += joined({facts_.str(blocks.name[b])});
            const auto given =
                std::ranges::equal_range(refs.range, blocks.statement[b].begin, {}, begin);
            for (auto call = given.begin(); call != given.end(); ++call) {
                const auto type =
                    refs.receiver_type[static_cast<std::size_t>(call - refs.range.begin())];
                out += joined({facts_.str(type)});
            }
        }
        return out;
    }

    const FileFacts& facts_;
    std::map<std::string_view, std::vector<std::uint32_t>> bindings_;
    std::vector<Binder> binders_;
    std::map<std::string_view, std::vector<const Binder*>> bound_; // by name, but for members
};

/// What the index says of one reference of a buffer that is as it was.
enum class Told : std::uint8_t {
    another, // it means another symbol than the one asked about
    guess,
    proven,
};

/// Of the references of a buffer that write one name. Each means what those of the indexed text did
/// that stood in the same definition and were written the same way, on a value of the same type,
/// below the same statements that say what the name is; and that only while the names which the
/// file wrote come from where they did: its imports, its own definitions, their types and their
/// bases.
class Unsaved {
public:
    /// Where references of the indexed text begin that are all written alike.
    using Alike = std::vector<std::uint32_t>;

    Unsaved(const FileFacts& indexed, const FileFacts& buffer, std::string_view name);

    /// Those that were as reference `ref` of the buffer is; null: it is new, it is written in
    /// another way, or what it goes by is another.
    const Alike* as(std::uint32_t ref) const {
        const auto known = as_.find(ref);
        return known == as_.end() ? nullptr : known->second;
    }

private:
    std::map<std::string, Alike> looks_; // of the indexed text
    std::map<std::uint32_t, const Alike*> as_;
};

Unsaved::Unsaved(const FileFacts& indexed, const FileFacts& buffer, std::string_view name) {
    Looks(indexed).each(name, [&](std::uint32_t ref, const std::string& look) {
        looks_[look].push_back(indexed.refs.range[ref].bytes.begin);
    });
    if (looks_.empty()) {
        return;
    }
    const Names used = names_used(indexed);
    Names known;
    for (const auto def : indexed.defs.qualified_name) {
        known.insert(indexed.str(def));
    }
    const Said before = said_by(indexed, used, known);
    const Said now = said_by(buffer, used, known);
    if (before.of_names != now.of_names || !std::ranges::includes(now.whole, before.whole)) {
        return;
    }
    Looks(buffer).each(name, [&](std::uint32_t ref, const std::string& look) {
        if (const auto were = looks_.find(look); were != looks_.end()) {
            as_.emplace(ref, &were->second);
        }
    });
}

/// What the index has of a symbol in a file, for told().
class Sites {
public:
    explicit Sites(std::span<const indexer::ReferenceSite> sites) {
        for (const auto& site : sites) {
            proven_.emplace(site.begin, site.certain);
        }
    }

    /// Of a reference that is as `were` were.
    Told told(const Unsaved::Alike& were) const {
        std::optional<Told> all;
        for (const auto begin : were) {
            const auto site = proven_.find(begin);
            const auto one = site == proven_.end() ? Told::another
                             : site->second        ? Told::proven
                                                   : Told::guess;
            if (all.value_or(one) != one) {
                return Told::guess;
            }
            all = one;
        }
        return all.value_or(Told::another);
    }

private:
    std::map<std::uint32_t, bool> proven_; // by where it begins
};

/// Of `found`, rows of the index, what the reference at `cursor` may mean by its text. `alone`:
/// what the text leaves open is proven too. Where it leaves out all, whatever else has the name is
/// a guess.
void hold(Service& service, const Context& ctx, const DocView& view, const Cursor& cursor,
          const std::stop_token& stop, bool alone, std::vector<Symbol>& found) {
    std::vector<Symbol> kept;
    std::set<Row> others;
    if (ctx.file && !found.empty()) {
        const std::array place{indexer::SitePlace{*ctx.file, cursor.begin, false}};
        std::vector<indexer::SymbolPlaces> asked;
        asked.reserve(found.size());
        for (const Symbol& each : found) {
            asked.push_back({ctx.snap->row_node(each.row), place});
        }
        const auto meanings =
            indexer::site_meanings(*ctx.snap, asked, name_scan(service, found.front(), 0, stop));
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (meanings[i].front() == indexer::SiteMeaning::other) {
                others.insert(found[i].row);
                continue;
            }
            found[i].certain = alone || meanings[i].front() == indexer::SiteMeaning::subject;
            kept.push_back(std::move(found[i]));
        }
    }
    if (kept.empty()) {
        // A common name can have thousands of same-family rows: stop at the cap
        // instead of resolving every one of them.
        for_same_name_rows(*ctx.snap, cursor.name, view.facts(stop).language, [&](Row row) {
            if (!others.contains(row)) {
                kept.push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, false, stop));
            }
            return kept.size() < kMaxGuesses;
        });
        std::erase_if(kept, [&](const Symbol& s) { return out_of_sight(s, view, cursor, stop); });
    }
    found = std::move(kept);
}

} // namespace

std::vector<LiveUse> live_uses(Service& service, const Symbol& symbol, std::uint32_t file,
                               const DocView& view, std::span<const indexer::ReferenceSite> sites,
                               const std::stop_token& stop) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const FileFacts& live = view.facts(stop);
    const Unsaved unsaved(snap.files()[file]->extracted->facts(), live, symbol.name);
    const Sites its(sites);
    std::map<const Unsaved::Alike*, Told> told; // each once, whatever number is alike
    std::vector<LiveUse> uses;
    std::vector<indexer::SitePlace> untold;
    std::vector<std::size_t> at; // each one's index among the uses
    for (std::uint32_t r = 0; r < live.refs.size(); ++r) {
        if (live.refs.keyword_owner(r) != nullptr || live.written(r) != symbol.name) {
            continue;
        }
        const auto* const were = unsaved.as(r);
        if (were != nullptr && !told.contains(were)) {
            told.emplace(were, its.told(*were));
        }
        if (were != nullptr && told.at(were) == Told::another) {
            continue;
        }
        if (were == nullptr) {
            const auto name = identifier_in(view.text(), live.refs.range[r].bytes, symbol.name);
            untold.push_back({file, name.begin, false});
            at.push_back(uses.size());
        }
        uses.push_back({r, were != nullptr && told.at(were) == Told::proven});
    }
    if (untold.empty()) {
        return uses;
    }
    const auto meanings = indexer::site_meanings(snap, snap.row_node(symbol.row), untold,
                                                 name_scan(service, symbol, 0, stop));
    for (std::size_t i = untold.size(); i-- > 0;) {
        uses[at[i]].certain = meanings[i] == indexer::SiteMeaning::subject;
        if (meanings[i] == indexer::SiteMeaning::other) {
            uses.erase(uses.begin() + static_cast<std::ptrdiff_t>(at[i]));
        }
    }
    return uses;
}

void hold_to_text(Service& service, const Context& ctx, const DocView& view, const Cursor& cursor,
                  std::uint32_t source, const std::stop_token& stop, std::vector<Symbol>& found) {
    if (found.empty() || !ctx.file) {
        return;
    }
    const indexer::IndexSnapshot& snap = *ctx.snap;
    const auto& record = *snap.files()[*ctx.file];
    if (record.is_config()) {
        return;
    }
    const Unsaved unsaved(record.extracted->facts(), view.facts(stop), cursor.name);
    const auto* const were = unsaved.as(cursor.index);
    if (were == nullptr) {
        hold(service, ctx, view, cursor, stop, false, found);
        return;
    }
    if (found.size() == 1) {
        return;
    }
    // The edges are of all that `source` writes: which of them is of this place?
    std::vector<Symbol> kept;
    for (const Symbol& each : found) {
        const auto twins = snap.graph().entity(snap.row_node(each.row));
        const auto sites = indexer::sites_between(snap, source, twins, cursor.name,
                                                  each.certain ? indexer::EdgeProof::proven
                                                               : indexer::EdgeProof::guess);
        const auto here = Sites(sites).told(*were);
        if (here != Told::another) {
            kept.push_back(each);
            kept.back().certain = here == Told::proven;
        }
    }
    if (!kept.empty()) {
        found = std::move(kept);
    }
}

void hold_in_sight(Service& service, const Context& ctx, const DocView& view, const Cursor& cursor,
                   const std::stop_token& stop, std::vector<Symbol>& found) {
    const bool indexed = ctx.file && std::ranges::find(found, kNoRow, &Symbol::row) == found.end();
    if (!ctx.snap || (!found.empty() && (cursor.kind != Cursor::Kind::reference || !indexed))) {
        return; // nothing says more of it
    }
    const bool alone = !found.empty() && view.facts(stop).refs.receiver[cursor.index].length == 0;
    hold(service, ctx, view, cursor, stop, alone, found);
}

} // namespace ulsp::lsp::detail
