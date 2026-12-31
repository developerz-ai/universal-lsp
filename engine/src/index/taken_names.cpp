#include "index/taken_names.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/declared_names.hpp"
#include "index/file_text.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/parse_budget.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::names_type;
using analysis::extract::names_value;
using analysis::extract::RefContext;
using analysis::extract::Span;

bool holds(const Span& span, std::uint32_t at) {
    return at >= span.begin && at < span.end;
}

/// Whether `inner` is a part of `outer`, and not all of it.
bool inside(const Span& inner, const Span& outer) {
    return inner != outer && outer.begin <= inner.begin && inner.end <= outer.end;
}

std::string_view after_blanks(std::string_view text) {
    return text.substr(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
}

/// Whether a bare name that nothing in its file declares is the language's own or everybody's,
/// `open(...)` of Python, and is the file's once that declares one. Not in Ruby, where it may be a
/// method of the class above.
bool has_names_of_its_own(std::string_view language) {
    constexpr std::array<std::string_view, 4> those{"python", "go", "php", "lua"};
    return speech(language) == speech("typescript") ||
           std::ranges::find(those, language) != those.end();
}

/// Whether what stands behind the name of a call begins its arguments.
bool begins_arguments(std::string_view behind, std::string_view language) {
    behind = after_blanks(behind);
    return behind.starts_with('(') || (language == "kotlin" && behind.starts_with('{'));
}

/// The line that `at` is on, for a reader.
NameUse use_at(std::uint32_t file, std::string_view text, std::uint32_t at, std::size_t length) {
    constexpr std::size_t longest = 160;
    const auto before = text.substr(0, at);
    const auto line = before.rfind('\n') + 1; // npos + 1 is 0
    const auto from = std::min(text.find_first_not_of(" \t", line), text.size());
    const auto code = text.substr(from, text.find('\n', at) - from);
    return {.file = file,
            .begin = at,
            .end = at + static_cast<std::uint32_t>(length),
            .line = static_cast<std::uint32_t>(std::ranges::count(before, '\n')),
            .code = core::one_line(std::string(core::utf8::head(code, longest)))};
}

/// The names of the members that the types of a file declare, by where they begin: nobody reads one
/// from the scopes around.
std::vector<Span> members_of(const FileFacts& facts) {
    const auto& defs = facts.defs;
    std::vector<Span> out;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto around = defs.parent[d];
        if (defs.kind[d] == DefKind::method || defs.kind[d] == DefKind::field ||
            (around != analysis::extract::kNone && names_type(defs.kind[around]))) {
            out.push_back(defs.name_range[d].bytes);
        }
    }
    std::ranges::sort(out, {}, &Span::begin);
    return out;
}

/// What a rename asks of one file after the other.
class Search {
public:
    Search(const IndexSnapshot& snap, std::uint32_t node, std::string_view name,
           const NameScan& scan)
        : snap_(snap), name_(name), scan_(scan) {
        const auto row = snap.graph().ref(node).row;
        old_name_ = snap.symbols().name(row);
        length_ = static_cast<std::uint32_t>(old_name_.size());
        subject_ = {&snap.files()[snap.row_file(row)]->extracted->surface(), snap.row_def(row)};
        kind_ = subject_.facts->defs.kind[subject_.def];
    }

    bool expired() const { return scan_.expired && scan_.expired(); }

    /// Adds what the names at `begins` of `file` would mean. False: it was not read to its end.
    bool read(std::uint32_t file, const std::vector<std::uint32_t>& begins, TakenNames& out) const {
        const auto& record = *snap_.files()[file];
        const FileText held(scan_, record.path);
        const auto text = held.view();
        if (!has_word(text, name_)) {
            return true;
        }
        const auto content = core::hash128(text);
        const auto* language = snap_.languages().find(record.language());
        if (content != record.content || !record.extracted->failure.empty() ||
            language == nullptr) {
            return false;
        }
        const analysis::parse::TimeLimit limit(kNamesTime);
        const auto facts = record.extracted->full();
        const auto size = static_cast<std::uint32_t>(text.size());
        const bool self = language->rules().receivers.implicit_self;
        File in{.text = text,
                .language = *language,
                .facts = *facts,
                .syntax = {snap_.read_places(), record.path, *language, snap_.languages(), text,
                           content, *facts, scan_.stop, record.extracted->prose()},
                .taken = {*facts, size, name_, subject_, self},
                .own = {*facts, size, old_name_, subject_, self},
                .members = members_of(*facts),
                .found = {}};
        bool whole = true;
        for (const auto begin : begins) {
            whole = !expired();
            if (!whole) {
                break;
            }
            look(in, begin);
        }
        for (const auto& [at, one] : in.found) {
            (one ? out.declared : out.beside).push_back(use_at(file, text, at, name_.size()));
        }
        return whole && !limit.over() && !scan_.stop.stop_requested();
    }

private:
    struct File {
        std::string_view text;
        const analysis::parse::Language& language;
        const FileFacts& facts;
        NameSyntax syntax;
        DeclaredNames taken; // by the new name
        DeclaredNames own;   // by the old one
        std::vector<Span> members;
        std::map<std::uint32_t, bool>
            found; // where it is declared, and whether one hides the other
    };

    /// Adds what the name at `begin`, one of the symbol's, would mean, or who would mean it.
    void look(File& in, std::uint32_t begin) const {
        if (const auto twice = in.own.handed_on(begin) ? in.taken.handed_on() : std::nullopt) {
            in.found[*twice] = true; // `export { load } from './a'` beside one of `fetch`
            return;
        }
        const auto next = std::ranges::upper_bound(in.members, begin, {}, &Span::begin);
        if (next != in.members.begin() && holds(*std::prev(next), begin)) {
            if (const auto twin = in.taken.beside_in_object(begin, in.text)) {
                in.found[*twin] = true;
            }
            return; // of a type: taken_beside() tells
        }
        const auto place = in.syntax.at(begin, begin + length_);
        const bool alone =
            place.kind == NamePlace::Kind::plain || place.kind == NamePlace::Kind::local;
        const bool behind = !place.receiver.empty() && !place.given;
        if (!alone || behind || in.taken.gives(old_name_, begin)) {
            return;
        }
        const auto spoken = place.language == nullptr ? in.language.id() : place.language->id();
        const auto other = meant(in, spoken, begin, length_);
        const auto own = in.own.seen_from(begin);
        if (!other) {
            const auto here = in.own.declared_at(begin);
            if (here && has_names_of_its_own(spoken)) { // one more thing in sight from then on
                for (const auto at : users(in, here->within, std::nullopt)) {
                    in.found.emplace(at, true);
                }
            }
            return;
        }
        // Declared nearer than the other the symbol stays what its uses mean. Who used that there?
        if (own && inside(own->within, other->within) &&
            users(in, own->within, other->at).empty()) {
            return;
        }
        auto& one = in.found.try_emplace(other->at, false).first->second;
        one = one || other->one;
    }

    /// What the new name means now to code at `begin`, where a name of `length` bytes stands.
    std::optional<Meant> meant(File& in, std::string_view spoken, std::uint32_t begin,
                               std::uint32_t length) const {
        const bool called = begins_arguments(in.text.substr(begin + length), spoken);
        const auto variable = variable_at(in, spoken, begin, called);
        return variable ? variable : in.taken.seen_from(begin);
    }

    std::optional<Meant> variable_at(File& in, std::string_view spoken, std::uint32_t begin,
                                     bool called) const {
        // It has a sigil, or what is called is looked for among the functions alone.
        constexpr std::array<std::string_view, 3> functions{"elixir", "java", "ruby"};
        if (spoken == "php" || spoken == "perl" ||
            (called && std::ranges::find(functions, spoken) != functions.end())) {
            return std::nullopt;
        }
        const auto seen = in.syntax.in_sight(name_, begin);
        if (!seen || in.taken.apart_at(seen->at)) {
            return std::nullopt;
        }
        if (const auto known = in.taken.declared_at(seen->at)) {
            return known;
        }
        const auto calls = called && spoken == "kotlin"
                               ? holds_a_function(in.text.substr(seen->at + name_.size()))
                               : std::optional(true);
        return calls.value_or(true)
                   ? std::optional(Meant{seen->at, seen->within, calls.has_value()})
                   : std::nullopt;
    }

    /// Whether the variable of Kotlin with `behind` after its name may be called: `: () -> Int` and
    /// `= { 3 }`, and not `: Int`. Nothing where that is not told.
    std::optional<bool> holds_a_function(std::string_view behind) const {
        behind = after_blanks(behind);
        if (behind.starts_with('=')) {
            const auto value = after_blanks(behind.substr(1));
            if (value.starts_with('{') || value.starts_with("::") || value.starts_with("fun")) {
                return true;
            }
            const bool literal = value.find_first_of("\"'0123456789") == 0;
            return literal ? std::optional(false) : std::nullopt;
        }
        if (!behind.starts_with(':')) {
            return std::nullopt; // `{ fetch -> load() }`, `for (fetch in all)`
        }
        const auto type = after_blanks(behind.substr(1));
        std::size_t end = 0;
        for (int depth = 0; end < type.size(); ++end) {
            const char c = type[end];
            if (depth == 0 && type.substr(end).starts_with("->")) {
                return true;
            }
            if (depth == 0 && std::string_view(",=){}\n").find(c) != std::string_view::npos) {
                break;
            }
            const bool arrow = c == '>' && end != 0 && type[end - 1] == '-';
            depth += c == '(' || c == '<' ? 1 : 0;
            depth -= c == ')' || (c == '>' && !arrow) ? 1 : 0;
        }
        const auto called =
            last_part(type.substr(0, std::min(end, type.find_first_of("<? \t\r\n"))));
        const auto& t = snap_.symbols();
        const bool other_name = std::ranges::any_of(snap_.exact(called), [&](auto row) {
            return t.name(row) == called && t.kind[row] == analysis::graph::NodeKind::type;
        });
        const bool runs = std::ranges::any_of(snap_.exact("invoke"), [&](auto row) {
            return owner_part(t.qualified_name(row)) == called;
        });
        return other_name || runs ? std::nullopt : std::optional(false);
    }

    /// Where the new name is used in `within` and means what is declared at `of`; nullopt: nothing
    /// that the file declares. The first few.
    std::vector<std::uint32_t> users(File& in, const Span& within,
                                     std::optional<std::uint32_t> of) const {
        constexpr std::size_t most = 60;
        const auto& refs = in.facts.refs;
        const auto length = static_cast<std::uint32_t>(name_.size());
        std::vector<std::uint32_t> out;
        for (std::uint32_t i = 0; i < refs.size() && out.size() < most; ++i) {
            const auto at = refs.range[i].bytes.begin;
            if (refs.receiver[i].length != 0 || !holds(within, at) ||
                in.facts.written(i) != name_ || !of_our_kind(in, i)) {
                continue;
            }
            const auto place = in.syntax.at(at, at + length);
            if (place.kind != NamePlace::Kind::plain &&
                (place.kind != NamePlace::Kind::local || !of)) {
                continue;
            }
            const auto spoken = place.language == nullptr ? in.language.id() : place.language->id();
            const auto now = meant(in, spoken, at, length);
            if (now ? now->at == of : !of) {
                out.push_back(at);
            }
        }
        return out;
    }

    /// Whether reference `ref` may mean a thing of the symbol's kind: a type of TypeScript is no
    /// value, a function of PHP is what is called, and what a preprocessor or an import names is
    /// told apart.
    bool of_our_kind(const File& in, std::uint32_t ref) const {
        const auto context = in.facts.refs.context[ref];
        if (context == RefContext::import || context == RefContext::macro ||
            in.facts.refs.keyword_owner(ref) != nullptr) {
            return false;
        }
        if (in.facts.language == "php") {
            const bool value = context == RefContext::read || context == RefContext::write;
            return context == RefContext::call ? analysis::extract::callable(kind_)
                                               : !value && names_type(kind_);
        }
        return speech(in.facts.language) != speech("typescript") ||
               (context == RefContext::type ? names_type(kind_) : names_value(kind_));
    }

    const IndexSnapshot& snap_;
    std::string_view name_;
    const NameScan& scan_;
    std::string_view old_name_;
    std::uint32_t length_ = 0;
    DefinedIn subject_;
    DefKind kind_ = DefKind::function;
};

} // namespace

TakenNames taken_names(const IndexSnapshot& snap, std::uint32_t node,
                       std::span<const SitePlace> places, std::string_view name,
                       const NameScan& scan) {
    std::map<std::uint32_t, std::vector<std::uint32_t>> files;
    for (const SitePlace& place : places) {
        files[place.file].push_back(place.begin);
    }
    const Search search(snap, node, name, scan);
    TakenNames out;
    bool late = false;
    for (const auto& [file, begins] : files) {
        const auto& record = *snap.files()[file];
        if (record.is_config()) {
            continue;
        }
        late = late || search.expired();
        // Of a file that nobody has the time to open, the words that it was indexed with.
        const bool read = late
                              ? !analysis::extract::may_have(record.extracted->beside().words, name)
                              : search.read(file, begins, out);
        if (!read) {
            out.unread.push_back(file);
        }
    }
    const auto path = [&](std::uint32_t file) -> const std::string& {
        return snap.files()[file]->path;
    };
    std::ranges::sort(out.unread, {}, path);
    for (auto* list : {&out.declared, &out.beside}) {
        std::ranges::sort(*list, {},
                          [&](const NameUse& use) { return std::tie(path(use.file), use.begin); });
    }
    return out;
}

} // namespace ulsp::indexer
