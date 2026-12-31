#include "index/taken_names.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/called_variables.hpp"
#include "index/declared_names.hpp"
#include "index/far_names.hpp"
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

/// The places of a name that nobody is told more of.
constexpr std::size_t kUsesTold = 60;

bool holds(const Span& span, std::uint32_t at) {
    return at >= span.begin && at < span.end;
}

/// Whether `inner` is a part of `outer`, and not all of it.
bool inside(const Span& inner, const Span& outer) {
    return inner != outer && outer.begin <= inner.begin && inner.end <= outer.end;
}

/// Whether a function and a variable of one name are two things in the language, told apart by
/// whether one is called.
bool has_functions_apart(std::string_view language) {
    constexpr std::array<std::string_view, 4> those{"bash", "java", "perl", "powershell"};
    return std::ranges::find(those, language) != those.end();
}

/// What a rename asks of one file: the names of the symbol in it, and the code that sees that.
struct Asked {
    std::vector<std::uint32_t> begins;
    std::vector<FarNames::Region> regions;
};

/// What a rename asks of one file after the other.
class Search {
public:
    /// `nodes`: the symbol, and what is renamed with it.
    Search(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes, std::string_view name,
           const NameScan& scan, FarNames& names)
        : snap_(snap), name_(name), scan_(scan), far_(names) {
        for (const auto node : nodes) {
            for (const auto twin : snap.graph().entity(node)) {
                const auto row = snap.graph().ref(twin).row;
                all_.push_back(
                    {&snap.files()[snap.row_file(row)]->extracted->surface(), snap.row_def(row)});
            }
        }
        const auto row = snap.graph().ref(nodes.front()).row;
        old_name_ = snap.symbols().name(row);
        length_ = static_cast<std::uint32_t>(old_name_.size());
        subject_ = {&snap.files()[snap.row_file(row)]->extracted->surface(), snap.row_def(row)};
        kind_ = subject_.facts->defs.kind[subject_.def];
    }

    bool expired() const { return scan_.expired && scan_.expired(); }

    /// Whether the new name means something at one of those places of `file` though that may write
    /// it nowhere: a base of a type around has it, or another file of the package. `text`: the
    /// file's, where it is at hand.
    bool is_seen_unwritten(std::uint32_t file, const Asked& asked, std::string_view text) const {
        const auto& facts = snap_.files()[file]->extracted->surface();
        const auto behind = [&](std::uint32_t at) { // `till.load`, and not `...load()`
            return at > 1 && at <= text.size() && text[at - 1] == '.' && text[at - 2] != '.';
        };
        return std::ranges::any_of(asked.begins, [&](std::uint32_t at) {
            return !behind(at) && far_.member_at(file, facts, at);
        });
    }

    /// Adds what the names that are `asked` of in `file` would mean. False: it was not read to its
    /// end.
    bool read(std::uint32_t file, const Asked& asked, TakenNames& out) const {
        const auto& record = *snap_.files()[file];
        const FileText held(scan_, record.path);
        const auto text = held.view();
        if (!has_word(text, name_) && !is_seen_unwritten(file, asked, text)) {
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
        File in{.file = file,
                .text = text,
                .language = *language,
                .facts = *facts,
                .syntax = {snap_.read_places(), record.path, *language, snap_.languages(), text,
                           content, *facts, scan_.stop, record.extracted->prose()},
                .taken = {*facts, size, name_, subject_, self},
                .own = {*facts, size, old_name_, subject_, self},
                .members = members_of(*facts),
                .found = {},
                .elsewhere = {}};
        bool whole = true;
        for (const auto begin : asked.begins) {
            whole = !expired();
            if (!whole) {
                break;
            }
            look(in, begin);
        }
        for (const auto& region : asked.regions) {
            newly_seen(in, region);
        }
        out.more = out.more || in.more;
        out.more_beside = out.more_beside || in.more_beside;
        for (const auto& [at, one] : in.found) {
            (one ? out.declared : out.beside).push_back(use_at(file, text, at, name_.size()));
        }
        for (const auto& [row, one] : in.elsewhere) {
            out.elsewhere.push_back({.row = row, .one = one});
        }
        return whole && !limit.over() && !scan_.stop.stop_requested();
    }

private:
    struct File {
        std::uint32_t file = 0;
        std::string_view text;
        const analysis::parse::Language& language;
        const FileFacts& facts;
        NameSyntax syntax;
        DeclaredNames taken; // by the new name
        DeclaredNames own;   // by the old one
        std::vector<Span> members;
        std::map<std::uint32_t, bool>
            found; // where it is declared, and whether one hides the other
        std::map<analysis::index::Row, bool>
            elsewhere;            // the same of what the text does not declare
        bool more = false;        // that one hides, than are told of
        bool more_beside = false; // the same of the others
    };

    /// Adds what the name at `begin`, one of the symbol's, would mean, or who would mean it.
    void look(File& in, std::uint32_t begin) const {
        if (const auto twice = in.own.handed_on(begin) ? in.taken.handed_on() : std::nullopt) {
            in.found[*twice] = true; // `export { load } from './a'` beside one of `fetch`
            return;
        }
        const auto next = std::ranges::upper_bound(in.members, begin, {}, &Span::begin);
        if (next != in.members.begin() && holds(*std::prev(next), begin)) {
            if (const auto twin = in.syntax.key_beside(name_, begin)) {
                in.found[*twin] = true;
            }
            return; // of a type: taken_beside() tells
        }
        const auto place = in.syntax.at(begin, begin + length_);
        const bool alone =
            place.kind == NamePlace::Kind::plain || place.kind == NamePlace::Kind::local;
        const bool behind = !place.receiver.empty() && !place.given;
        if (in.taken.gives(old_name_, begin)) {
            return;
        }
        const auto here = in.own.declared_at(begin);
        const bool imported = here && here->at != begin;
        if (!alone || behind) {
            if (imported) { // `import shop.load`
                newly_seen(in, {here->within});
            }
            return;
        }
        const auto spoken = place.language == nullptr ? in.language.id() : place.language->id();
        const auto other = meant(in, spoken, begin, length_);
        const auto own = in.own.seen_from(begin);
        const auto member = far_.member_at(in.file, in.facts, begin);
        if (member && (!other || inside(member->within, other->within)) &&
            !(own && inside(own->within, member->within))) {
            add_far(in, *member);
            return;
        }
        if (!other) {
            if (imported) { // one more thing in sight from then on
                newly_seen(in, {here->within});
            }
            return;
        }
        // Declared nearer than the other the symbol stays what its uses mean. Who used that there?
        if (own && inside(own->within, other->within) && !is_used(in, own->within, other->at)) {
            return;
        }
        auto& one = in.found.try_emplace(other->at, false).first->second;
        one = one || other->one;
    }

    static void add_far(File& in, const FarNames::Member& member) {
        auto& one = in.elsewhere.try_emplace(member.row, false).first->second;
        one = one || member.one;
    }

    /// Adds what the new name means now in `region`, which sees the symbol by it from then on, but
    /// for what is nearer: where that is declared, or where it is used and nothing here declares
    /// it.
    void newly_seen(File& in, const FarNames::Region& region) const {
        const auto& refs = in.facts.refs;
        const auto length = static_cast<std::uint32_t>(name_.size());
        std::size_t told_of = 0; // one place, however often it is meant
        for (std::uint32_t i = 0; i < refs.size(); ++i) {
            const auto at = used_at(in, i);
            if (!at || !holds(region.within, *at) || goes_past(in, i, region.is_file())) {
                continue;
            }
            const auto place = in.syntax.at(*at, *at + length);
            const bool local = place.kind == NamePlace::Kind::local;
            if (place.kind != NamePlace::Kind::plain && !local) {
                continue;
            }
            const auto& spoken = place.language == nullptr ? in.language : *place.language;
            const auto now = meant(in, spoken.id(), *at, length);
            if (now ? !inside(region.within, now->within) : local) {
                continue;
            }
            const auto member = far_.member_at(in.file, in.facts, *at);
            if (member && member->of_package) {
                continue; // that is nearer than the symbol, and stays what is meant
            }
            if (member && !inside(region.within, member->within)) {
                if (member->within == region.within) { // two bases of one type have it
                    add_far(in, *member);
                }
                continue;
            }
            const auto told = now ? now->at : *at;
            const bool one = region.proven && (!now || now->one) &&
                             !may_be_another(in, spoken, i, *at, region.within);
            if (told_of == kUsesTold && !in.found.contains(told)) {
                (one ? in.more : in.more_beside) = true;
                if (one) {
                    return;
                }
                continue; // for one that is hidden, which is worth more than all of these
            }
            const auto [known, fresh] = in.found.try_emplace(told, false);
            known->second = known->second || one;
            told_of += fresh ? 1 : 0;
        }
    }

    /// Whether reference `ref` at `at` may mean something nearer than `within` that nobody knows
    /// here: a member of a base of another program or of what a block runs on, or a variable, where
    /// `spoken` has no query of its scopes.
    bool may_be_another(File& in, const analysis::parse::Language& spoken, std::uint32_t ref,
                        std::uint32_t at, const Span& within) const {
        return (!names_type(kind_) && spoken.scope_query() == nullptr) ||
               in.facts.refs.receiver_type[ref].length != 0 ||
               far_.may_be_inherited(in.file, in.facts, at, within) || in.syntax.in_block(at);
    }

    /// What the new name means now to code at `begin`, where a name of `length` bytes stands.
    std::optional<Meant> meant(File& in, std::string_view spoken, std::uint32_t begin,
                               std::uint32_t length) const {
        const bool called = begins_arguments(in.text.substr(begin + length), spoken);
        const auto variable = variable_at(in, spoken, begin, called);
        const auto declared = variable ? variable : in.taken.seen_from(begin);
        const auto given =
            names_type(kind_) ? in.syntax.type_parameter(name_, begin) : std::nullopt;
        return given && !(declared && inside(declared->within, given->within))
                   ? std::optional(Meant{given->at, given->within})
                   : declared;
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
                               ? holds_a_function(snap_, in.text.substr(seen->at + name_.size()))
                               : std::optional(true);
        return calls.value_or(true)
                   ? std::optional(Meant{seen->at, seen->within, calls.has_value()})
                   : std::nullopt;
    }

    /// Whether the new name is used in `within` and means what is declared at `of`.
    bool is_used(File& in, const Span& within, std::uint32_t of) const {
        const auto length = static_cast<std::uint32_t>(name_.size());
        for (std::uint32_t i = 0; i < in.facts.refs.size(); ++i) {
            const auto at = used_at(in, i);
            if (!at || !holds(within, *at) || goes_past(in, i, false)) {
                continue;
            }
            const auto place = in.syntax.at(*at, *at + length);
            if (place.kind != NamePlace::Kind::plain && place.kind != NamePlace::Kind::local) {
                continue;
            }
            const auto spoken = place.language == nullptr ? in.language.id() : place.language->id();
            if (const auto now = meant(in, spoken, *at, length); now && now->at == of) {
                return true;
            }
        }
        return false;
    }

    /// Where reference `ref` writes the new name with nothing before it, for what may be of the
    /// symbol's kind.
    std::optional<std::uint32_t> used_at(const File& in, std::uint32_t ref) const {
        const auto& refs = in.facts.refs;
        const auto begin = refs.range[ref].bytes.begin;
        const auto receiver = in.facts.str(refs.receiver[ref]);
        if (receiver.empty()) {
            return in.facts.written(ref) == name_ && of_our_kind(in, ref) ? std::optional(begin)
                                                                          : std::nullopt;
        }
        // The package of `fmt.Println()` is no reference of its own. Between the two are a dot and
        // blanks.
        constexpr std::size_t most = 256;
        const auto from = begin - std::min<std::size_t>(begin, name_.size() + most);
        const auto before = in.text.substr(from, begin - from);
        const auto package = in.facts.language == "go" && receiver == name_
                                 ? before.rfind(name_)
                                 : std::string_view::npos;
        return package == std::string_view::npos
                   ? std::nullopt
                   : std::optional(static_cast<std::uint32_t>(from + package));
    }

    /// Whether reference `ref` may mean a thing of the symbol's kind: a type is no value in
    /// TypeScript, and what is called no type or variable where the language has functions apart;
    /// what a preprocessor or an import names is none of either.
    bool of_our_kind(const File& in, std::uint32_t ref) const {
        const auto context = in.facts.refs.context[ref];
        const std::string_view language = in.facts.language;
        const bool runs = analysis::extract::callable(kind_);
        const bool value = context == RefContext::read || context == RefContext::write;
        const bool of_a_type = context == RefContext::type || context == RefContext::inherit ||
                               context == RefContext::instantiate;
        if (context == RefContext::import || context == RefContext::macro ||
            in.facts.refs.keyword_owner(ref) != nullptr) {
            return false;
        }
        if (language == "php") {
            return context == RefContext::call ? runs : !value && names_type(kind_);
        }
        if (speech(language) == speech("typescript")) {
            return context == RefContext::type ? names_type(kind_) : names_value(kind_);
        }
        if (speech(language) == speech("ruby")) { // what begins with a capital is no method
            return of_a_type || context == RefContext::constant
                       ? !runs
                       : runs && context != RefContext::write;
        }
        if (analysis::extract::named_by_arity(language)) { // `length([1])` is no `length/2`
            const auto passed = context == RefContext::call ? in.facts.refs.passed(ref)
                                                            : std::optional<std::uint8_t>(0);
            return (runs || kind_ == DefKind::macro) && (!passed || can_take_any(*passed));
        }
        if (of_a_type || (context == RefContext::decorate && language != "python")) {
            return !runs;
        }
        return has_functions_apart(language) ? (context == RefContext::call) == runs
                                             : !runs || context != RefContext::write;
    }

    bool can_take_any(unsigned passed) const {
        return std::ranges::any_of(all_, [&](const DefinedIn& of) { return can_take(of, passed); });
    }

    /// Whether call `ref` passes what the symbol does not take, and so goes on to what it meant:
    /// Kotlin looks farther out then, and in C++ all at the top of a file are overloads.
    bool goes_past(const File& in, std::uint32_t ref, bool top) const {
        const auto passed = in.facts.language == "kotlin" || (in.facts.language == "cpp" && top)
                                ? in.facts.arity->passes(ref)
                                : std::nullopt;
        return passed && analysis::extract::callable(kind_) && !can_take_any(*passed);
    }

    const IndexSnapshot& snap_;
    std::string_view name_;
    const NameScan& scan_;
    FarNames& far_;
    std::string_view old_name_;
    std::uint32_t length_ = 0;
    DefinedIn subject_;
    std::vector<DefinedIn> all_; // that, its other declarations, and what is renamed with it
    DefKind kind_ = DefKind::function;
};

} // namespace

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

TakenNames taken_names(const IndexSnapshot& snap, std::uint32_t node,
                       std::span<const SitePlace> places, std::string_view name,
                       const NameScan& scan, std::span<const std::uint32_t> along) {
    TakenNames out;
    if (places.empty()) {
        return out;
    }
    std::vector<std::uint32_t> nodes{node};
    nodes.insert(nodes.end(), along.begin(), along.end());
    FarNames names(snap, nodes, name);
    std::map<std::uint32_t, Asked> files;
    for (const SitePlace& place : places) {
        files[place.file].begins.push_back(place.begin);
    }
    for (auto& [file, regions] : names.regions()) {
        files[file].regions = std::move(regions);
    }
    const Search search(snap, nodes, name, scan, names);
    bool late = false;
    for (const auto& [file, asked] : files) {
        const auto& record = *snap.files()[file];
        if (record.is_config()) {
            continue;
        }
        const bool may = analysis::extract::may_have(record.extracted->beside().words, name);
        const auto told = out.declared.size();
        const auto beside = out.beside.size();
        // What no proven region has hides nothing, and enough of that is told of.
        const bool enough =
            out.more ||
            (out.more_beside && std::ranges::none_of(asked.regions, &FarNames::Region::proven));
        if (asked.begins.empty() && (!may || enough)) {
            continue;
        }
        late = late || search.expired();
        // Of a file that nobody has the time to open, the words that it was indexed with.
        const bool read = late ? !may && !search.is_seen_unwritten(file, asked, {})
                               : search.read(file, asked, out);
        if (!read) {
            out.unread.push_back(file);
        }
        // The word alone is none: it may be a parameter there.
        if (asked.begins.empty() && told >= kUsesTold && out.declared.size() > told) {
            out.declared.resize(told);
            out.more = true;
        }
        if (asked.begins.empty() && beside >= kUsesTold && out.beside.size() > beside) {
            out.beside.resize(beside);
            out.more_beside = true;
        }
    }
    const auto path = [&](std::uint32_t file) -> const std::string& {
        return snap.files()[file]->path;
    };
    std::ranges::sort(out.unread, {}, path);
    // The surest of each.
    std::ranges::sort(out.elsewhere, {},
                      [](const TakenBeside& each) { return std::pair(each.row, !each.one); });
    const auto again = std::ranges::unique(out.elsewhere, {}, &TakenBeside::row);
    out.elsewhere.erase(again.begin(), again.end());
    for (auto* list : {&out.declared, &out.beside}) {
        std::ranges::sort(*list, {},
                          [&](const NameUse& use) { return std::tie(path(use.file), use.begin); });
    }
    return out;
}

} // namespace ulsp::indexer
