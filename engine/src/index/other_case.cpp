#include "index/other_case.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/prose.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "index/file_now.hpp"
#include "index/name_subject.hpp"
#include "index/syntax_text.hpp"
#include "index/text_lines.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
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
using analysis::parse::parent_of;
using analysis::parse::type_of;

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

/// Whether the word at `at` is a member: `$t->area()`, `T::area()`.
bool behind_an_object(std::string_view text, std::uint32_t at) {
    const auto before = text.substr(0, text.find_last_not_of(" \t\r\n", at - 1) + 1);
    return before.ends_with("->") || before.ends_with("::");
}

/// What a file of PHP says of the words that spell a name otherwise.
class PhpFile {
public:
    /// `php`: the language that `text` is in.
    PhpFile(const IndexSnapshot& snap, const analysis::parse::Language& php, const FileFacts& facts,
            std::string_view text, std::optional<analysis::extract::ProseMap> prose,
            std::stop_token stop)
        : snap_(snap), php_(php), facts_(facts), text_(text), prose_(std::move(prose)),
          stop_(std::move(stop)) {}

    /// Whether the word at `word` may mean it: no comment, string or variable does.
    bool may_mean(const Asked& asked, Span word) {
        if (const auto import = import_at(word)) {
            const auto spec = facts_.str(facts_.imports.spec[*import]);
            return !asked.method && is_kind(spec, asked) &&
                   names_all_of(spec, asked) && // and no name that it gives
                   spec.ends_with(text_.substr(word.begin, word.end - word.begin));
        }
        const auto before = qualifier(text_, word.begin);
        if (same_but_for_case(before.substr(0, own_space.size()), own_space)) {
            return in_own_space(asked, word, before.substr(own_space.size()));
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
    static constexpr std::string_view own_space = "namespace\\";

    /// Whether the word is `AREA` of `namespace\AREA()`, `below` before it: of the namespace around
    /// it, whatever the file imports. No reference tells of it, so its syntax does.
    bool in_own_space(const Asked& asked, Span word, std::string_view below) {
        return !asked.method && !is_prose(word) &&
               is_called(word).value_or(!asked.type) != asked.type &&
               same_but_for_case(
                   space_around(analysis::extract::definition_at(facts_, word.begin)) +
                       std::string(below),
                   space_of(asked));
    }

    bool is_prose(Span word) {
        if (prose_) {
            return prose_->at(word.begin, word.end).has_value();
        }
        const auto* tree = tree_at(word.begin);
        return tree != nullptr &&
               type_of(ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()),
                                                         word.begin, word.end)) != "name";
    }

    /// Null where the text was not read.
    const SyntaxText::Tree* tree_at(std::uint32_t at) {
        if (!syntax_) {
            syntax_.emplace(php_, snap_.languages(), text_, stop_);
        }
        const auto* tree = syntax_->covering(at, stop_);
        return tree != nullptr && tree->tree ? tree : nullptr;
    }

    /// Whether the name that ends in the word is what a call runs: not one of `new
    /// namespace\TILL()`, or of `#[namespace\TILL(1)]`. Nothing where the text was not read.
    std::optional<bool> is_called(Span word) {
        const auto* tree = tree_at(word.begin);
        if (tree == nullptr) {
            return std::nullopt;
        }
        TSNode name = ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()),
                                                        word.begin, word.end);
        TSNode up = parent_of(name);
        for (; type_of(up) == "relative_name" || type_of(up) == "qualified_name";
             up = parent_of(up)) {
            name = up;
        }
        return type_of(up) == "function_call_expression" &&
               ts_node_eq(analysis::parse::field(up, "function"), name);
    }

    /// `Shop\` of `Shop\Till`.
    static std::string_view space_of(const Asked& asked) {
        return asked.whole.substr(0, asked.whole.size() - asked.name.size());
    }

    std::optional<std::uint32_t> import_at(Span word) const {
        const auto& ranges = facts_.imports.range;
        const auto at = std::ranges::find_if(ranges, [&](const auto& range) {
            return range.bytes.begin <= word.begin && word.end <= range.bytes.end;
        });
        return at == ranges.end() ? std::nullopt
                                  : std::optional(static_cast<std::uint32_t>(at - ranges.begin()));
    }

    /// Whether import `spec` takes such a thing: PHP has `use function` and `use const` too.
    static bool is_kind(std::string_view spec, const Asked& asked) {
        return asked.type ? spec.find(' ') == std::string_view::npos
                          : spec.starts_with("function ");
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
               related_types(snap_, type, asked.owner, facts_.language);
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
        return kin(own                               ? class_around(refs.enclosing[ref])
                   : refs.receiver_is_path[ref] != 0 ? receiver
                                                     : told,
                   asked);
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
        if (asked.type ? called || value : !called || behind_an_object(text_, word.begin)) {
            return false; // a constant, a method, or a function of a type's name
        }
        const auto space = space_of(asked);
        const auto before = qualifier(text_, word.begin);
        if (before.starts_with('\\')) {
            return same_but_for_case(before.substr(1), space);
        }
        if (!before.empty()) {
            return same_but_for_case(whole_of(before, ref), space);
        }
        const auto& imports = facts_.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            if (!is_seen(i, ref)) {
                continue;
            }
            const auto spec = facts_.str(imports.spec[i]);
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto bound = facts_.str(imports.bound_names[imports.first_bound[i] + k]);
                if (same_but_for_case(bound, asked.name) && is_kind(spec, asked)) {
                    return spec.ends_with(bound) && names_all_of(spec, asked);
                }
            }
        }
        // Of its own namespace; and a function that this has not is the global one.
        const auto around = space_around(facts_.refs.enclosing[ref]);
        return same_but_for_case(around, space) ||
               (space.empty() && !asked.type && !has_function(around + std::string(asked.name)));
    }

    bool has_function(std::string_view whole) const {
        const auto& t = snap_.symbols();
        return std::ranges::any_of(snap_.exact(last_part(whole)), [&](Row row) {
            return t.kind[row] == NodeKind::function && t.language(row) == "php" &&
                   same_but_for_case(t.qualified_name(row), whole);
        });
    }

    /// The definition of the namespace around what stands in definition `def`, kNone for none.
    std::uint32_t namespace_of(std::uint32_t def) const {
        const auto& defs = facts_.defs;
        while (def != kNone && defs.kind[def] != DefKind::module) {
            def = defs.parent[def];
        }
        return def;
    }

    /// Whether import `import` is of the namespace that reference `ref` stands in: a file may have
    /// several, and what one of them imports the next does not.
    bool is_seen(std::uint32_t import, std::uint32_t ref) const {
        const auto at = facts_.imports.range[import].bytes.begin;
        return namespace_of(analysis::extract::definition_at(facts_, at)) ==
               namespace_of(facts_.refs.enclosing[ref]);
    }

    /// The name of that namespace, `Shop\`; "" for none.
    std::string space_around(std::uint32_t def) const {
        const auto& defs = facts_.defs;
        def = namespace_of(def);
        return def == kNone ? std::string{}
                            : std::string(facts_.str(defs.qualified_name[def])) + '\\';
    }

    /// `Shop\Sub\` of the `S\Sub\` in front of reference `ref` below `use Shop as S;`, else that in
    /// its own namespace.
    std::string whole_of(std::string_view before, std::uint32_t ref) const {
        const auto first = before.substr(0, before.find('\\'));
        const auto rest = before.substr(first.size() + 1);
        const auto& imports = facts_.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            if (!is_seen(i, ref)) {
                continue;
            }
            auto spec = facts_.str(imports.spec[i]);
            spec.remove_prefix(spec.starts_with('\\') ? 1 : 0);
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto bound = facts_.str(imports.bound_names[imports.first_bound[i] + k]);
                if (same_but_for_case(bound, first) && spec.find(' ') == std::string_view::npos) {
                    return std::string(spec) + '\\' + std::string(rest);
                }
            }
        }
        return space_around(facts_.refs.enclosing[ref]) + std::string(before);
    }

    const IndexSnapshot& snap_;
    const analysis::parse::Language& php_;
    const FileFacts& facts_;
    std::string_view text_;
    std::optional<analysis::extract::ProseMap> prose_; // none of what an editor shows
    std::stop_token stop_;
    std::optional<SyntaxText> syntax_; // for the first name that needs it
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
        FileText text(scan, record.path);
        std::vector<std::pair<const std::vector<Asked>*, std::vector<Span>>> spelled;
        for (const auto& [name, asked] : by_name) {
            if (auto words = spelled_in(text.view(), name); !words.empty()) {
                spelled.emplace_back(&asked, std::move(words));
            }
        }
        if (spelled.empty()) {
            continue;
        }
        FileNow now(snap, scan, file, std::move(text));
        const auto* php = snap.languages().find(record.language());
        if (php == nullptr || now.facts() == nullptr) {
            for (const auto& [asked, words] : spelled) {
                leave(*asked, 1); // nothing is known of its places
            }
            continue;
        }
        PhpFile in(snap, *php, *now.facts(), now.text(), now.prose(), scan.stop);
        for (const auto& [asked, words] : spelled) {
            Lines lines(now.text());
            for (const Asked& each : *asked) {
                NameUses& uses = out[each.at];
                for (const Span word : words) {
                    if (!in.may_mean(each, word)) {
                        continue;
                    }
                    if (uses.unexplained.size() >= scan.limit) {
                        uses.more = true;
                        break;
                    }
                    uses.unexplained.push_back(lines.use(file, word.begin, each.name.size()));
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
