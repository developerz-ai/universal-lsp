#include "index/other_case.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/core/hash.hpp"
#include "index/file_text.hpp"
#include "index/name_subject.hpp"
#include "index/text_lines.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::name_byte;
using analysis::extract::RefContext;
using analysis::extract::Span;
using analysis::graph::names_type;
using analysis::graph::NodeKind;
using analysis::index::Row;

namespace {

constexpr char low(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

struct Asked {
    std::size_t at = 0; // in what the caller asked of
    std::string_view name;
    std::string_view whole; // `Shop\Till`, `Shop\Till::open`
    std::string_view owner; // the type of a method
    bool type = false;
    bool method = false;
};

/// Those of `nodes` whose name PHP reads in any case.
std::vector<Asked> asked_of(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes) {
    const auto& t = snap.symbols();
    std::vector<Asked> out;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto row = snap.graph().ref(nodes[i]).row;
        if (row == kNoIndex || t.language(row) != "php") {
            continue;
        }
        const auto kind = t.kind[row];
        const bool method = kind == NodeKind::method;
        if (!method && kind != NodeKind::function && !names_type(kind)) {
            continue;
        }
        const Row up = t.parent[row];
        out.push_back(
            {i, t.name(row), t.qualified_name(row),
             method && up != analysis::index::SymbolTable::kNoRow ? t.name(up) : std::string_view{},
             names_type(kind), method});
    }
    return out;
}

/// The words of `text` that are `name` in another case.
std::vector<Span> spelled_in(std::string_view text, std::string_view name) {
    std::vector<Span> out;
    const char first = low(name.front());
    for (std::size_t at = 0; at + name.size() <= text.size(); ++at) {
        if (low(text[at]) != first || (at != 0 && name_byte(text[at - 1]))) {
            continue;
        }
        const auto end = at + name.size();
        const auto word = text.substr(at, name.size());
        if (word != name && same_but_for_case(word, name) &&
            (end == text.size() || !name_byte(text[end]))) {
            out.push_back({static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(end)});
        }
    }
    return out;
}

/// `Shop\Sub\` in front of the word at `at`; "" for none.
std::string_view qualifier(std::string_view text, std::uint32_t at) {
    auto from = at;
    while (from != 0 && (name_byte(text[from - 1]) || text[from - 1] == '\\')) {
        --from;
    }
    return text.substr(from, at - from);
}

/// What a file of PHP says of the words that spell a name otherwise.
class PhpFile {
public:
    PhpFile(const IndexSnapshot& snap, const FileFacts& facts, std::string_view text)
        : snap_(snap), facts_(facts), text_(text) {}

    /// Whether the word at `word` may mean it: no comment, string or variable does.
    bool may_mean(const Asked& asked, Span word) const {
        if (const auto import = import_at(word)) {
            const auto spec = facts_.str(facts_.imports.spec[*import]);
            return !asked.method && names_all_of(spec, asked) && // and no name that it gives
                   spec.ends_with(text_.substr(word.begin, word.end - word.begin));
        }
        const auto& refs = facts_.refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            const auto range = refs.range[r].bytes;
            if (range.begin <= word.begin && range.end == word.end) {
                return asked.method ? calls_one_of(asked, r) : names(asked, r, word);
            }
        }
        return asked.method && declares_one(asked, word);
    }

private:
    std::optional<std::uint32_t> import_at(Span word) const {
        const auto& ranges = facts_.imports.range;
        const auto at = std::ranges::find_if(ranges, [&](const auto& range) {
            return range.bytes.begin <= word.begin && word.end <= range.bytes.end;
        });
        return at == ranges.end() ? std::nullopt
                                  : std::optional(static_cast<std::uint32_t>(at - ranges.begin()));
    }

    /// `function Shop\area` of an import, `Shop\Till`.
    static bool names_all_of(std::string_view spec, const Asked& asked) {
        return same_but_for_case(spec.substr(spec.find_last_of(' ') + 1), asked.whole);
    }

    /// Whether `type`, as the file writes it, may be the one that has the method, or one of its
    /// kin.
    bool kin(std::string_view type, const Asked& asked) const {
        type = last_part(type);
        const auto known = snap_.exact(type);
        const bool ours = std::ranges::any_of(known, [&](Row row) {
            return names_type(snap_.symbols().kind[row]) && snap_.symbols().name(row) == type;
        });
        return !ours || type.empty() || same_but_for_case(type, asked.owner) ||
               related_types(snap_, type, asked.owner);
    }

    /// The class around definition `def`, "" for none.
    std::string_view class_around(std::uint32_t def) const {
        const auto& defs = facts_.defs;
        while (def != kNone && !analysis::extract::names_type(defs.kind[def])) {
            def = defs.parent[def];
        }
        return def == kNone ? std::string_view{} : facts_.str(defs.name[def]);
    }

    bool calls_one_of(const Asked& asked, std::uint32_t ref) const {
        const auto& refs = facts_.refs;
        const auto receiver = facts_.str(refs.receiver[ref]);
        if (receiver.empty() || refs.context[ref] != RefContext::call) {
            return false; // a function, a property, or the constant `OPEN` beside the method
        }
        const bool own = receiver == "$this" || receiver == "self" || receiver == "static" ||
                         receiver == "parent";
        const auto told = facts_.str(refs.receiver_type[ref]);
        if (!own && refs.receiver_is_path[ref] == 0 && told.empty() && spelled_so(ref)) {
            return false; // nobody says of what it is, and another method has the very name
        }
        return kin(own                               ? class_around(refs.enclosing[ref])
                   : refs.receiver_is_path[ref] != 0 ? receiver
                                                     : told,
                   asked);
    }

    /// Whether a method of PHP is called exactly as `ref` spells it.
    bool spelled_so(std::uint32_t ref) const {
        const auto& t = snap_.symbols();
        const auto name = facts_.str(facts_.refs.name[ref]);
        const auto known = snap_.exact(name);
        return std::ranges::any_of(known, [&](Row row) {
            return t.kind[row] == NodeKind::method && t.name(row) == name &&
                   t.language(row) == "php";
        });
    }

    bool declares_one(const Asked& asked, Span word) const {
        const auto& defs = facts_.defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (defs.name_range[d].bytes.begin == word.begin) {
                return defs.kind[d] == DefKind::method && kin(class_around(defs.parent[d]), asked);
            }
        }
        return false;
    }

    /// Whether reference `ref`, whose last word is at `word`, may be the function or the type.
    bool names(const Asked& asked, std::uint32_t ref, Span word) const {
        const auto context = facts_.refs.context[ref];
        const bool called = context == RefContext::call;
        const bool value = context == RefContext::read || context == RefContext::write;
        if (asked.type ? called || value : !called) {
            return false; // a constant, or a function of a type's name
        }
        const auto space = asked.whole.substr(0, asked.whole.size() - asked.name.size());
        const auto before = qualifier(text_, word.begin);
        if (before.starts_with('\\')) {
            return same_but_for_case(before.substr(1), space);
        }
        if (!before.empty()) {
            // `Sub\TILL` below a `use` or in a namespace of any name: that its last part fits.
            return same_but_for_case(last_part(before.substr(0, before.size() - 1)),
                                     last_part(space.substr(0, space.size() - !space.empty())));
        }
        const auto& imports = facts_.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto spec = facts_.str(imports.spec[i]);
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto bound = facts_.str(imports.bound_names[imports.first_bound[i] + k]);
                if (same_but_for_case(bound, asked.name) &&
                    spec.starts_with("function ") == !asked.type) {
                    return spec.ends_with(bound) && names_all_of(spec, asked);
                }
            }
        }
        // Of its own namespace; and a function that this has not is the global one.
        return (space.empty() && !asked.type) || in_namespace(space);
    }

    bool in_namespace(std::string_view space) const {
        bool any = false;
        for (std::uint32_t d = 0; d < facts_.defs.size(); ++d) {
            if (facts_.defs.kind[d] == DefKind::module) {
                any = true;
                if (same_but_for_case(std::string(facts_.str(facts_.defs.qualified_name[d])) + "\\",
                                      space)) {
                    return true;
                }
            }
        }
        return !any && space.empty();
    }

    const IndexSnapshot& snap_;
    const FileFacts& facts_;
    std::string_view text_;
};

} // namespace

bool same_but_for_case(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, {}, low, low);
}

void uses_in_another_case(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                          const NameScan& scan, std::span<NameUses> out) {
    std::map<std::string_view, std::vector<Asked>> by_name; // one for all that a family has
    for (const Asked& each : asked_of(snap, nodes)) {
        by_name[each.name].push_back(each);
    }
    const auto leave = [&](const std::vector<Asked>& asked, std::size_t files) {
        for (const Asked& each : asked) {
            if (NameUses& uses = out[each.at]; !uses.more) {
                uses.complete = false;
                uses.left = false;
                uses.unread += files;
            }
        }
    };
    std::size_t unread = 0;
    for (std::uint32_t file = 0; !by_name.empty() && file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (record.language() != "php" || record.is_config() ||
            (scan.only && !std::ranges::binary_search(*scan.only, file))) {
            continue;
        }
        if (unread != 0 || (scan.expired && scan.expired())) {
            ++unread;
            continue;
        }
        const FileText text(scan, record.path);
        for (const auto& [name, asked] : by_name) {
            const auto words = spelled_in(text.view(), name);
            if (words.empty()) {
                continue;
            }
            if (core::hash128(text.view()) != record.content) {
                leave(asked, 1); // nothing is known of its places
                continue;
            }
            const auto facts = record.extracted->full(); // of few files: none is kept
            const PhpFile in(snap, *facts, text.view());
            Lines lines(text.view());
            for (const Asked& each : asked) {
                NameUses& uses = out[each.at];
                for (const Span word : words) {
                    if (!in.may_mean(each, word)) {
                        continue;
                    }
                    if (uses.unexplained.size() >= scan.limit) {
                        uses.more = true;
                        break;
                    }
                    uses.unexplained.push_back(lines.use(file, word.begin, name.size()));
                }
            }
        }
    }
    if (unread != 0) {
        for (const auto& [name, asked] : by_name) {
            leave(asked, unread);
        }
    }
}

} // namespace ulsp::indexer
