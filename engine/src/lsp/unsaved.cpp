#include "lsp/unsaved.hpp"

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

using analysis::extract::RefContext;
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
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto spec = facts.str(im.spec[i]);
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            const auto name = facts.str(im.bound_names[k]);
            // `import store.tills` binds `store`; Python's `*` and Go's `.` any name at all.
            if (name == "*" || name == "." || used.contains(name.substr(0, name.find('.')))) {
                const auto seen = im.bound_visible[k];
                const auto in = seen.empty() ? kNone : enclosing_def(facts, seen.begin);
                say({spec, name, facts.str(im.exported_names[k]), std::to_string(im.conditional[i]),
                     full_name(in)});
            }
        }
        if (im.bound_count[i] == 0) {
            out.whole.insert(spec);
        }
    }
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (used.contains(facts.str(defs.name[d]))) {
            say({full_name(d), to_string(defs.kind[d]), facts.str(defs.type[d]),
                 facts.called_with(d), facts.receiver_of(d)});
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
    explicit Looks(const FileFacts& facts) : facts_(facts) {
        for (std::uint32_t b = 0; b < facts.bindings.size(); ++b) {
            bindings_[facts.str(facts.bindings.name[b])].push_back(b);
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
        return joined({in == kNone ? "" : facts_.str(defs.qualified_name[in]),
                       in == kNone ? "" : to_string(defs.kind[in]),
                       std::to_string(in == kNone ? 0 : defs.ordinal[in]),
                       to_string(refs.context[ref]), receiver,
                       std::to_string(refs.receiver_is_path[ref]),
                       facts_.str(refs.receiver_type[ref]),
                       std::to_string(static_cast<unsigned>(refs.receiver_via[ref])),
                       std::to_string(refs.mixin[ref]),
                       std::to_string(facts_.arity->passes(ref).value_or(UINT8_MAX)),
                       held(receiver.empty() ? facts_.written(ref) : receiver, ref),
                       blocks_around(refs.range[ref].bytes.begin)});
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
};

/// What the index says of one reference of a buffer.
enum class Told : std::uint8_t {
    nothing, // it is new, it is written in another way, or what it goes by is another
    another, // it means another symbol than the one asked about
    guess,
    proven,
};

/// Of the references of a buffer that write one name. Each means what those of the indexed text did
/// that stood in the same definition and were written the same way, on a value of the same type;
/// and that only while the names which the file wrote come from where they did: its imports, its
/// own definitions, their types and their bases.
class Unsaved {
public:
    /// `sites`: what the index has of the symbol in the file.
    Unsaved(const FileFacts& indexed, const FileFacts& buffer, std::string_view name,
            std::span<const indexer::ReferenceSite> sites);

    Told of(std::uint32_t ref) const {
        const auto told = told_.find(ref);
        return told == told_.end() ? Told::nothing : told->second;
    }

private:
    std::map<std::uint32_t, Told> told_; // by reference of the buffer
};

Unsaved::Unsaved(const FileFacts& indexed, const FileFacts& buffer, std::string_view name,
                 std::span<const indexer::ReferenceSite> sites) {
    std::map<std::uint32_t, bool> proven; // by where it begins
    for (const auto& site : sites) {
        proven.emplace(site.begin, site.certain);
    }
    std::map<std::string, Told> looks;
    Looks(indexed).each(name, [&](std::uint32_t ref, const std::string& look) {
        const auto site = proven.find(indexed.refs.range[ref].bytes.begin);
        const auto told = site == proven.end() ? Told::another
                          : site->second       ? Told::proven
                                               : Told::guess;
        const auto [known, fresh] = looks.try_emplace(look, told);
        if (!fresh && known->second != told) {
            known->second = Told::guess;
        }
    });
    if (looks.empty()) {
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
        if (const auto as = looks.find(look); as != looks.end()) {
            told_.emplace(ref, as->second);
        }
    });
}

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
    }
    found = std::move(kept);
}

} // namespace

std::vector<LiveUse> live_uses(Service& service, const Symbol& symbol, std::uint32_t file,
                               const DocView& view, std::span<const indexer::ReferenceSite> sites,
                               const std::stop_token& stop) {
    const indexer::IndexSnapshot& snap = *symbol.snap;
    const FileFacts& live = view.facts(stop);
    const Unsaved unsaved(snap.files()[file]->extracted->facts(), live, symbol.name, sites);
    std::vector<LiveUse> uses;
    std::vector<indexer::SitePlace> untold;
    std::vector<std::size_t> at; // each one's index among the uses
    for (std::uint32_t r = 0; r < live.refs.size(); ++r) {
        const auto told = unsaved.of(r);
        if (live.refs.keyword_owner(r) != nullptr || live.written(r) != symbol.name ||
            told == Told::another) {
            continue;
        }
        if (told == Told::nothing) {
            const auto name = identifier_in(view.text(), live.refs.range[r].bytes, symbol.name);
            untold.push_back({file, name.begin, false});
            at.push_back(uses.size());
        }
        uses.push_back({r, told == Told::proven});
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
                  const std::stop_token& stop, std::vector<Symbol>& found) {
    if (found.empty() || !ctx.file) {
        return;
    }
    const auto& record = *ctx.snap->files()[*ctx.file];
    if (record.is_config() ||
        Unsaved(record.extracted->facts(), view.facts(stop), cursor.name, {}).of(cursor.index) !=
            Told::nothing) {
        return;
    }
    hold(service, ctx, view, cursor, stop, false, found);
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
