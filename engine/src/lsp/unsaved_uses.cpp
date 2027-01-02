#include "lsp/unsaved_uses.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/disk_looks.hpp"
#include "engine/index/queries.hpp"
#include "index/place_verdict.hpp"
#include "index/single_refs.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/led_files.hpp"
#include "lsp/may_mean.hpp"
#include "lsp/members.hpp"
#include "lsp/other_names.hpp"
#include "lsp/owners.hpp"
#include "lsp/receivers.hpp"
#include "lsp/unsaved.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::RefContext;
using How = Spelled::How;

enum class Means : std::uint8_t { it, perhaps, another };

/// Whether neither the type around `def` nor what that is built on, all of it known, has a member
/// that is called `name`.
bool lacks(Owners& owners, std::uint32_t def, std::string_view name) {
    const auto around = Owners::around(owners.here(), def);
    std::vector<Declared> open;
    if (around) {
        open.push_back(*around);
    }
    std::set<std::pair<const FileFacts*, std::uint32_t>> seen;
    while (!open.empty()) {
        const Declared type = std::move(open.back());
        open.pop_back();
        if (!seen.emplace(type.in.facts, type.def).second) {
            continue; // a base twice, or a cycle
        }
        const auto members = owners.members(type);
        if (std::ranges::find(members, name, &Declared::name) != members.end()) {
            return false; // two of the name, or it had been found
        }
        const auto& refs = type.in.facts->refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (refs.context[r] != RefContext::inherit || refs.enclosing[r] != type.def) {
                continue;
            }
            auto base = owners.base(type.in, r);
            if (!base) {
                return false; // a library's
            }
            open.push_back(std::move(*base));
        }
    }
    return around.has_value();
}

Writer text_of(const Asked& ask) {
    return {ask.facts, ask.ctx, ask.view->text(), ask.view->language()->rules()};
}

/// What the places of its name may mean of one symbol.
class Uses {
public:
    /// Of the texts of the folder of `symbol`, whose index is `snap`.
    Uses(Service& service, const Symbol& symbol, const indexer::IndexSnapshot& snap,
         const std::stop_token& stop)
        : service_(service), symbol_(symbol), stop_(stop), may_(service, symbol, snap, stop) {}

    const std::string& language() const { return may_.language(); }

    MayMean& may() { return may_; }

    Means at(Asked& ask, const Spelled& place) {
        const Cursor& cursor = place.cursor;
        if (cursor.kind == Cursor::Kind::definition) {
            return Means::another; // a definition is no use
        }
        if (cursor.kind == Cursor::Kind::reference &&
            !may_.is_as_meant(means_a_method(ask.facts, cursor.index))) {
            return Means::another; // `$other->map` is no `map()`
        }
        if (place.how == How::quoted) {
            const auto type = type_in_a_string(ask, cursor);
            return !type || type->empty() ? Means::perhaps : of(type->front());
        }
        if (may_.member() && place.shorthand) {
            return Means::perhaps; // of what the braces make, or take apart
        }
        if (place.how == How::key) {
            // `const { run } = require('./run')`
            const bool may =
                may_.member() || may_.names_its_file(modules_of(ask.facts, cursor.name));
            return may ? Means::perhaps : Means::another;
        }
        if (const auto jump = reaches(ask, cursor, symbol_); jump != Reaches::nothing) {
            return jump == Reaches::another                     ? Means::another
                   : jump == Reaches::among || place.handed_out ? Means::perhaps
                                                                : Means::it;
        }
        if (const auto member = member_meant(ask, cursor)) {
            return of(member->symbol);
        }
        const bool member = place.how == How::member;
        if (may_.type() && !member) { // the only type of the name, where a file needs no import
            Owners owners(service_, ask.view, ask.ctx, stop_);
            if (const auto type = owners.named(cursor.name, owners.here())) {
                return of(owners.symbol(*type));
            }
        }
        if (const auto taken =
                imported(service_, ask.ctx, *ask.view, cursor, stop_)) { // that nothing here has
            const bool may = std::ranges::any_of(
                *taken, [&](const Symbol& each) { return of(each) == Means::it; });
            return may || from_its_file(ask.facts, cursor) ? Means::perhaps : Means::another;
        }
        const Writer text = text_of(ask);
        if (!may_.member() && member && !may_.behind(text, place.behind)) {
            return Means::another;
        }
        const auto receiver = cursor.kind == Cursor::Kind::reference
                                  ? ask.facts.str(ask.facts.refs.receiver[cursor.index])
                                  : std::string_view{};
        const auto& language = ask.facts.language;
        if ((own_word(receiver, language) &&
             !own_word_declared(ask.facts, receiver, cursor.enclosing, cursor.begin)) ||
            indexer::base_word(receiver, language)) {
            Owners owners(service_, ask.view, ask.ctx, stop_);
            return lacks(owners, cursor.enclosing, cursor.name) ? Means::another : Means::perhaps;
        }
        return member || may_.bare(text) ? Means::perhaps : Means::another;
    }

    /// Whether the place defines what an object has that no type here names (alike_defs.hpp): it
    /// may be given as the type that the symbol is a member of. Of a text that nobody typed
    /// typed_kin() does not say so.
    bool may_implement(const Asked& ask, const Spelled& place) const {
        Def def;
        def.facts = &ask.facts;
        def.def = place.cursor.index;
        return may_.member() && place.cursor.kind == Cursor::Kind::definition &&
               of_unnamed_object(def);
    }

    /// Whether reference `ref` of `text`, which nothing explains, may mean it.
    bool may_mean(const Writer& text, std::uint32_t ref) {
        const auto& refs = text.facts.refs;
        const auto receiver = text.facts.str(refs.receiver[ref]);
        return receiver.empty()
                   ? may_.bare(text)
                   : may_.member() ||
                         may_.behind(text, {receiver, refs.receiver_is_path[ref] != 0});
    }

private:
    Means of(const Symbol& other) const {
        return same_definition(other, symbol_) ? Means::it : Means::another;
    }

    bool from_its_file(const FileFacts& facts, const Cursor& cursor) const {
        const auto receiver = cursor.kind == Cursor::Kind::reference
                                  ? facts.str(facts.refs.receiver[cursor.index])
                                  : std::string_view{};
        const auto name = receiver.empty() ? std::string_view(cursor.name)
                                           : receiver.substr(0, receiver.find_first_of(".:\\-"));
        return symbol_.row == kNoRow && may_.names_its_file(modules_of(facts, name));
    }

    Service& service_;
    const Symbol& symbol_;
    std::stop_token stop_;
    MayMean may_;
};

/// Adds what `document` writes of the symbol of `uses`. `typed`: somebody has it open.
void add_written(Uses& uses, Places& places, Asked ask, std::string_view name, bool typed,
                 std::vector<Site>& out) {
    for (const Spelled& place : spelled_in(ask, name)) {
        const auto means =
            !typed && uses.may_implement(ask, place) ? Means::perhaps : uses.at(ask, place);
        if (means == Means::another) {
            continue;
        }
        const auto& cursor = place.cursor;
        const bool write = cursor.kind == Cursor::Kind::reference &&
                           ask.facts.refs.context[cursor.index] == RefContext::write;
        out.push_back(
            {places.doc(ask.view), {cursor.begin, cursor.end}, means == Means::it, write, false});
    }
}

} // namespace

std::vector<Site> unsaved_uses(Service& service, Places& places, const Symbol& symbol,
                               const std::stop_token& stop) {
    std::vector<Site> out;
    const auto snap = symbol.snap     ? symbol.snap
                      : symbol.folder ? symbol.folder->snapshot(stop)
                                      : nullptr;
    if (!snap || symbol.module != kNone) {
        return out;
    }
    Uses uses(service, symbol, *snap, stop);
    const auto led = led_files(service, symbol, snap, stop);
    auto documents = unsaved_documents(service, symbol.folder, *snap, uses.language());
    std::erase_if(documents, [&](const Unsaved& each) {
        // The index has a text of it to go by (live_uses).
        return each.file && (symbol.row != kNoRow || led.contains(*each.file));
    });
    const auto typed = documents.size();
    std::ranges::move(as_new(service, symbol.folder, snap, led), std::back_inserter(documents));
    for (std::size_t d = 0; d < documents.size(); ++d) {
        add_written(uses, places, asked_of(service, symbol.folder, snap, documents[d], stop),
                    symbol.name, d < typed, out);
    }
    return out;
}

std::vector<Site> uses_of_its_old_name(Service& service, Places& places, const Symbol& symbol,
                                       const std::string& old_name, const std::stop_token& stop) {
    std::vector<Site> out;
    const auto snap = symbol.folder ? symbol.folder->snapshot(stop) : nullptr;
    if (!snap) {
        return out;
    }
    Symbol before = symbol;
    before.name = old_name;
    Uses uses(service, before, *snap, stop);
    for (const auto& document : unsaved_documents(service, symbol.folder, *snap, uses.language())) {
        if (!document.file) {
            add_written(uses, places, asked_of(service, symbol.folder, snap, document, stop),
                        old_name, true, out);
        }
    }
    return out;
}

std::vector<Site> uses_ahead(Service& service, Places& places, const Symbol& symbol,
                             const std::stop_token& stop) {
    std::vector<Site> out;
    const auto snap = symbol.folder ? symbol.folder->snapshot(stop) : nullptr;
    if (!snap || symbol.row != kNoRow) {
        return out;
    }
    Uses uses(service, symbol, *snap, stop);
    auto changed = led_files(service, symbol, snap, stop); // those are unsaved_uses()'s
    bool held = uses.may().held_by_a_file();
    for (const auto& document : unsaved_documents(service, symbol.folder, *snap, uses.language())) {
        if (document.file) {
            changed.insert(*document.file);
        }
        if (document.view->language() == nullptr) {
            continue;
        }
        const Asked ask = asked_of(service, symbol.folder, snap, document, stop);
        held = held || uses.may().holds_the_module(text_of(ask));
    }
    const auto& languages = snap->languages();
    const auto family = languages.family(uses.language());
    indexer::DiskLooks looks;
    for (std::uint32_t f = 0; f < snap->files().size(); ++f) {
        const auto& record = *snap->files()[f];
        if (record.is_config() || changed.contains(f) ||
            languages.family(record.extracted->summary().language) != family) {
            continue;
        }
        if (stop.stop_requested()) {
            throw core::Cancelled("lsp references", "stopped while files were read",
                                  "none: the request was cancelled");
        }
        if (!looks.as_indexed(*snap, symbol.folder->root, f)) {
            const auto now = places.file(*symbol.folder, record.path);
            if (!now || !may_use(now->locator->text(), symbol.name, uses.language())) {
                continue; // it is gone from the disk, or has no use of it
            }
            if (now->content != record.content) {
                // It was written since: nothing that the index has of it says what it may mean.
                for (const auto& anew : as_new(service, symbol.folder, snap, {f})) {
                    add_written(uses, places, asked_of(service, symbol.folder, snap, anew, stop),
                                symbol.name, false, out);
                }
                continue;
            }
        }
        if (!analysis::extract::may_have(record.extracted->beside().words, symbol.name)) {
            continue;
        }
        const FileFacts& facts = record.extracted->facts();
        const auto* language = languages.find(facts.language);
        if (language == nullptr) {
            continue;
        }
        const Context ctx{symbol.folder, record.path, snap, f};
        indexer::ProvenOf proven(*snap, f, symbol.name);
        Places::Text text{};
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            if (!writes(facts, r, symbol.name) || facts.refs.keyword_owner(r) != nullptr ||
                !proven.of(r, facts.refs.enclosing[r]).empty()) {
                continue;
            }
            if (text.locator == nullptr) {
                auto loaded = places.file(*symbol.folder, record.path);
                if (!loaded) {
                    break; // it is gone from the disk
                }
                text = std::move(*loaded);
            }
            const std::string_view written = text.locator->text();
            if (uses.may_mean({facts, ctx, written, language->rules(), !held}, r)) {
                const auto span = identifier_in(written, facts.refs.range[r].bytes, symbol.name);
                const bool write = facts.refs.context[r] == RefContext::write;
                out.push_back({text, span, false, write, false});
            }
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
