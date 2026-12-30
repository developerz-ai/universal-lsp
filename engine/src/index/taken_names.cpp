#include "index/taken_names.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "index/file_text.hpp"
#include "index/name_syntax.hpp"
#include "index/parse_budget.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::names_type;
using analysis::extract::names_value;
using analysis::extract::Span;

bool holds(const Span& span, std::uint32_t at) {
    return at >= span.begin && at < span.end;
}

/// Whether a variable never hides what is written at a place that ends at `end`: it has a sigil, or
/// what is called is looked for among the functions alone.
bool variables_are_apart(std::string_view language, std::string_view text, std::size_t end) {
    constexpr std::array<std::string_view, 4> called{"elixir", "java", "kotlin", "ruby"};
    return language == "php" || language == "perl" ||
           (end < text.size() && text[end] == '(' &&
            std::ranges::find(called, language) != called.end());
}

/// Whether a thing of kind `a` and one of kind `b` may have one name side by side: `mod load` and
/// `fn load` of Rust, a type of TypeScript that is no value.
bool kinds_are_apart(std::string_view language, DefKind a, DefKind b) {
    if (language == "typescript" || language == "tsx") {
        return !(names_value(a) && names_value(b)) && !(names_type(a) && names_type(b));
    }
    const auto type = [](DefKind kind) { return names_type(kind) || kind == DefKind::module; };
    return (language == "rust" || language == "java" || language == "c") && type(a) != type(b);
}

/// The definitions and imports of one file that have the name, beside a thing of kind `kind`.
class Declared {
public:
    Declared(const FileFacts& facts, std::string_view name, DefKind kind, bool implicit_self)
        : facts_(facts), implicit_self_(implicit_self) {
        const auto& defs = facts.defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (facts.str(defs.name[d]) == name &&
                !kinds_are_apart(facts.language, defs.kind[d], kind)) {
                defs_.push_back(d);
            }
            if (is_member(d)) {
                members_.push_back(defs.name_range[d].bytes);
            }
        }
        std::ranges::sort(members_, {}, &Span::begin);
        const auto& imports = facts.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto bound = imports.first_bound[i] + k;
                if (imports.reexport[i] == 0 && facts.str(imports.bound_names[bound]) == name) {
                    bound_.emplace_back(i, bound);
                }
            }
        }
    }

    /// Whether the name at `at` is that of a member where its type declares it: nobody reads it
    /// from the scopes around.
    bool declares_member(std::uint32_t at) const {
        const auto next = std::ranges::upper_bound(members_, at, {}, &Span::begin);
        return next != members_.begin() && holds(*std::prev(next), at);
    }

    /// Whether one import statement has both: `import { load as fetch }`.
    bool in_one_import(std::uint32_t a, std::uint32_t b) const {
        return std::ranges::any_of(facts_.imports.range, [&](const auto& range) {
            return holds(range.bytes, a) && holds(range.bytes, b);
        });
    }

    /// Where the one that code at `at` sees is declared.
    std::optional<std::uint32_t> seen_from(std::uint32_t at) const {
        const auto& defs = facts_.defs;
        for (const auto d : defs_) {
            const auto around = defs.parent[d];
            const bool here = around == kNone || holds(defs.range[around].bytes, at);
            const bool seen = is_member(d) ? implicit_self_ && around != kNone && here : here;
            if (seen) {
                return defs.name_range[d].bytes.begin;
            }
        }
        for (const auto& [import, bound] : bound_) {
            const auto& visible = facts_.imports.bound_visible;
            if (holds(facts_.imports.range[import].bytes, at)) {
                continue;
            }
            if (bound >= visible.size() || visible[bound].begin == visible[bound].end ||
                holds(visible[bound], at)) {
                return facts_.imports.range[import].bytes.begin;
            }
        }
        return std::nullopt;
    }

private:
    bool is_member(std::uint32_t def) const {
        const auto& defs = facts_.defs;
        const auto around = defs.parent[def];
        return defs.kind[def] == DefKind::method || defs.kind[def] == DefKind::field ||
               (around != kNone && names_type(defs.kind[around]));
    }

    const FileFacts& facts_;
    bool implicit_self_;
    std::vector<std::uint32_t> defs_;
    std::vector<Span> members_; // the names of those that a type declares
    std::vector<std::pair<std::uint32_t, std::uint32_t>> bound_; // import, bound name
};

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

/// What a rename asks of one file after the other.
class Search {
public:
    Search(const IndexSnapshot& snap, std::uint32_t node, std::string_view name,
           const NameScan& scan)
        : snap_(snap), name_(name), scan_(scan) {
        const auto row = snap.graph().ref(node).row;
        length_ = static_cast<std::uint32_t>(snap.symbols().name(row).size());
        kind_ = snap.files()[snap.row_file(row)]->extracted->surface().defs.kind[snap.row_def(row)];
    }

    bool expired() const { return scan_.expired && scan_.expired(); }

    /// Adds what the names at `begins` of `file` would mean. False: it was not read to its end.
    bool read(std::uint32_t file, const std::vector<std::uint32_t>& begins,
              std::vector<NameUse>& out) const {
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
        const Declared declared(*facts, name_, kind_, language->rules().receivers.implicit_self);
        NameSyntax syntax(snap_.read_places(), record.path, *language, snap_.languages(), text,
                          content, *facts, scan_.stop, record.extracted->prose());
        std::set<std::uint32_t> found;
        bool whole = true;
        for (const auto begin : begins) {
            whole = !expired();
            if (!whole) {
                break;
            }
            if (const auto at = meant(syntax, declared, *language, text, begin)) {
                found.insert(*at);
            }
        }
        for (const auto at : found) {
            out.push_back(use_at(file, text, at, name_.size()));
        }
        return whole && !limit.over() && !scan_.stop.stop_requested();
    }

private:
    /// Where that is declared which the name at `begin` would mean.
    std::optional<std::uint32_t> meant(NameSyntax& syntax, const Declared& declared,
                                       const analysis::parse::Language& language,
                                       std::string_view text, std::uint32_t begin) const {
        const auto end = begin + length_;
        const auto place = syntax.at(begin, end);
        const bool alone =
            place.kind == NamePlace::Kind::plain || place.kind == NamePlace::Kind::local;
        const bool behind = !place.receiver.empty() && !place.given;
        if (!alone || behind || declared.declares_member(begin)) {
            return std::nullopt;
        }
        const auto spoken = place.language == nullptr ? language.id() : place.language->id();
        auto at =
            variables_are_apart(spoken, text, end) ? std::nullopt : syntax.in_sight(name_, begin);
        at = at ? at : declared.seen_from(begin);
        return at && declared.in_one_import(*at, begin) ? std::nullopt : at;
    }

    const IndexSnapshot& snap_;
    std::string_view name_;
    const NameScan& scan_;
    std::uint32_t length_ = 0;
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
                              : search.read(file, begins, out.declared);
        if (!read) {
            out.unread.push_back(file);
        }
    }
    const auto path = [&](std::uint32_t file) -> const std::string& {
        return snap.files()[file]->path;
    };
    std::ranges::sort(out.unread, {}, path);
    std::ranges::sort(out.declared, {},
                      [&](const NameUse& use) { return std::tie(path(use.file), use.begin); });
    return out;
}

} // namespace ulsp::indexer
