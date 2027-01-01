// A symbol used from another language of its family by the name that has there: Kotlin's
// property `size` as Java's `cart.getSize()`, Java's `getName()` as Kotlin's `user.name`
// (analysis/resolve/accessors.hpp). The word is another one, so no search for the symbol's
// name finds it, and a rename has to say so: the name there follows this one.
#include "index/accessor_uses.hpp"

#include "analysis/resolve/accessors.hpp"
#include "analysis/resolve/types.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/queries.hpp"
#include "index/file_refs.hpp"
#include "index/file_text.hpp"
#include "index/known_words.hpp"
#include "index/name_syntax.hpp"
#include "index/short_names.hpp"
#include "index/single_refs.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::RefContext;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;

namespace {

/// A type's value, not one of its methods.
bool is_property(NodeKind kind) {
    return kind == NodeKind::field || kind == NodeKind::variable || kind == NodeKind::constant;
}

/// `name`, in a file of `language`, is an accessor of `target`, or the property it reads.
bool accessor_name(const IndexSnapshot& snap, std::string_view language, std::string_view name,
                   Row target) {
    const auto& t = snap.symbols();
    const auto own = t.name(target);
    return name != own && language != t.language(target) && // most, before what costs more
           (is_property(t.kind[target]) ? analysis::resolve::accessor_of(name, own)
                                        : analysis::resolve::accessor_of(own, name)) &&
           may_use_accessors(snap, language, target);
}

/// How many definitions a name has, looked up once: thousands of classes have a `getName`, and
/// each asks.
class Namesakes {
public:
    explicit Namesakes(const IndexSnapshot& snap) : snap_(snap) {}

    std::size_t of(std::string_view name) {
        const auto known = counted_.find(name);
        return known != counted_.end()
                   ? known->second
                   : counted_.emplace(name, snap_.exact(name).size()).first->second;
    }

private:
    const IndexSnapshot& snap_;
    std::map<std::string, std::size_t, std::less<>> counted_;
};

/// The names of `row` that `file`, of another language of its family, may use it by and have
/// no edge for it.
std::vector<std::string> names_elsewhere(const IndexSnapshot& snap, Row row, Namesakes& namesakes) {
    auto out = given_names(snap, row);
    const auto& t = snap.symbols();
    const auto own = t.name(row);
    const auto* language = snap.languages().find(t.language(row));
    if (language == nullptr) {
        return out;
    }
    std::vector<std::string> spelled;
    if (language->rules().receivers.elsewhere.accessors) {
        spelled = analysis::resolve::getters_of(own);
        std::ranges::move(analysis::resolve::setters_of(own), std::back_inserter(spelled));
    } else if (analysis::graph::callable(t.kind[row])) {
        spelled = analysis::resolve::properties_of(own);
    }
    std::ranges::copy_if(spelled, std::back_inserter(out), [&](const std::string& name) {
        return name != own &&
               namesakes.of(own) + namesakes.of(name) > analysis::resolve::kCandidateCap;
    });
    return out;
}

/// Whether an edge out of the definition around reference `ref` of file `file`, or out of the
/// file, says what it means: this symbol, another of the name, or one it is an accessor of.
bool explained(const IndexSnapshot& snap, std::uint32_t file,
               const analysis::extract::FileFacts& facts, std::uint32_t scope, std::uint32_t ref) {
    const auto name = facts.str(facts.refs.name[ref]);
    const auto alone = proven_ref(snap, file, ref);
    // `[Audit]` above a method that makes an `AuditAttribute`: the edge is of that one alone.
    const bool open = !alone.empty() && !snap.graph().dense(alone.front().node);
    return std::ranges::any_of(snap.graph().out(scope), [&](const QueryEdge& e) {
        const auto to = snap.graph().ref(e.node).row;
        return to != kNoIndex && is_dependency(e.kind) &&
               ((certain(e) && snap.symbols().name(to) == name) ||
                by_accessor(snap, facts, ref, to) ||
                (!open && by_short_name(snap, facts, ref, to)));
    });
}

/// The line that `at` is on, for a reader.
std::string line_at(std::string_view text, std::uint32_t at) {
    constexpr std::size_t longest = 160;
    const auto line_begin = text.rfind('\n', at == 0 ? 0 : at - 1);
    const auto from =
        text.find_first_not_of(" \t", line_begin == std::string_view::npos ? 0 : line_begin + 1);
    const auto line = text.substr(from, text.find('\n', at) - from);
    return core::one_line(std::string(core::utf8::head(line, longest)));
}

} // namespace

bool may_use_accessors(const IndexSnapshot& snap, std::string_view language, Row target) {
    const auto& t = snap.symbols();
    const auto kind = t.kind[target];
    const bool property = is_property(kind);
    if (language == t.language(target) || !(property || analysis::graph::callable(kind))) {
        return false;
    }
    const auto* here = snap.languages().find(language);
    const auto* there = snap.languages().find(t.language(target));
    return here != nullptr && there != nullptr && here->family() == there->family() &&
           here->rules().receivers.elsewhere.accessors != property &&
           there->rules().receivers.elsewhere.accessors == property;
}

std::vector<std::string> given_names(const IndexSnapshot& snap, Row row) {
    std::vector<std::string> out;
    const auto* language = snap.languages().find(snap.symbols().language(row));
    if (language == nullptr || !language->rules().receivers.elsewhere.file_class) {
        return out;
    }
    const auto& facts = snap.files()[snap.row_file(row)]->extracted->surface();
    const auto at = facts.defs.name_range[snap.row_def(row)].bytes.begin;
    const auto& given = *facts.namespace_aliases;
    for (std::size_t i = 0; i < given.size(); ++i) {
        if (given.target[i].length != 0 && given.statement[i].begin == at) {
            out.emplace_back(facts.str(given.name[i]));
        }
    }
    return out;
}

namespace {

/// A symbol that another language of its family has a name of its own for.
struct NamedElsewhere {
    std::size_t at = 0; // in the nodes asked about
    std::string_view language;
    std::string_view family;
    bool accessors = false; // has_accessors() of `language`
    std::vector<std::string> names;
    std::vector<std::string> given; // of those
    std::string_view brief;         // the one that its own language has: short_name()
};

/// Whether code of `language` reads a getter as a property (Kotlin's `user.name`), and has getters
/// for its own properties.
bool has_accessors(const IndexSnapshot& snap, std::string_view language) {
    const auto* known = snap.languages().find(language);
    return known != nullptr && known->rules().receivers.elsewhere.accessors;
}

/// Those of `nodes` that are, which nearly no symbol is.
std::vector<NamedElsewhere> named_elsewhere(const IndexSnapshot& snap,
                                            std::span<const std::uint32_t> nodes) {
    std::vector<NamedElsewhere> out;
    Namesakes namesakes(snap);
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto row = snap.graph().ref(nodes[i]).row;
        if (row == kNoIndex) {
            continue;
        }
        auto names = names_elsewhere(snap, row, namesakes);
        const auto brief = short_name(snap, row);
        if (!brief.empty()) {
            names.emplace_back(brief);
        }
        if (!names.empty()) {
            const auto language = snap.symbols().language(row);
            out.push_back({i, language, snap.languages().family(language),
                           has_accessors(snap, language), std::move(names), given_names(snap, row),
                           brief});
        }
    }
    return out;
}

/// The uses of all of them, from one pass over the files.
class UsesElsewhere {
public:
    UsesElsewhere(const IndexSnapshot& snap, const NameScan& scan,
                  const std::vector<NamedElsewhere>& asked, std::span<NameUses> out)
        : snap_(snap), scan_(scan), asked_(asked), out_(out) {
        for (std::size_t k = 0; k < asked.size(); ++k) {
            for (const auto& name : asked[k].names) {
                if (auto& who = by_name_[name]; who.empty() || who.back() != k) {
                    who.push_back(k);
                }
            }
        }
    }

    void run() {
        std::vector<std::string_view> names;
        names.reserve(by_name_.size());
        for (const auto& [name, who] : by_name_) {
            names.push_back(name);
        }
        KnownWords known(snap_, scan_, std::move(names));
        std::map<std::string_view, std::size_t> unread; // files, by language
        bool stopped = false;
        for (std::uint32_t file = 0; file < snap_.files().size(); ++file) {
            const auto& record = *snap_.files()[file];
            if (record.is_config() || !wanted_in(record.language()) ||
                (scan_.only && !std::ranges::binary_search(*scan_.only, file))) {
                continue;
            }
            stopped = stopped || (scan_.expired && scan_.expired());
            if (stopped) {
                ++unread[record.language()];
            } else if (known.may_have_one(file)) {
                read(file);
            }
        }
        for (const NamedElsewhere& each : asked_) {
            NameUses& uses = out_[each.at];
            for (const auto& [language, files] : unread) {
                if (!uses.more && speaks_of(each, language)) {
                    uses.complete = false;
                    uses.left = false; // the deadline's, not most_parsed's
                    uses.unread += files;
                }
            }
        }
    }

private:
    /// Whether code of `language` may use `each` by a name of its own: by one it was given, or by
    /// an accessor, which one of the two languages alone has.
    bool speaks_of(const NamedElsewhere& each, std::string_view language) const {
        if (language == each.language) {
            return !each.brief.empty();
        }
        return snap_.languages().family(language) == each.family &&
               (!each.given.empty() || has_accessors(snap_, language) != each.accessors);
    }

    /// The same by `name`, one of its names.
    bool speaks_of(const NamedElsewhere& each, std::string_view language,
                   std::string_view name) const {
        if (language == each.language || name == each.brief) {
            return language == each.language && name == each.brief;
        }
        return speaks_of(each, language) &&
               (has_accessors(snap_, language) != each.accessors || is_given(each, name));
    }

    static bool is_given(const NamedElsewhere& each, std::string_view name) {
        return std::ranges::find(each.given, name) != each.given.end();
    }

    /// Of any that is asked about; every file of a language asks the same.
    bool wanted_in(std::string_view language) {
        const auto [at, fresh] = wanted_.try_emplace(language, false);
        if (fresh) {
            at->second = std::ranges::any_of(
                asked_, [&](const NamedElsewhere& each) { return speaks_of(each, language); });
        }
        return at->second;
    }

    /// A file with a name asked about that is not what was indexed: nothing is known of its places.
    void leave(std::string_view language, const FileText& text) {
        const bool short_told = scan_.short_told && text.shown();
        for (const NamedElsewhere& each : asked_) {
            NameUses& uses = out_[each.at];
            if (!uses.more && std::ranges::any_of(each.names, [&](const auto& name) {
                    return speaks_of(each, language, name) && !(short_told && name == each.brief) &&
                           has_word(text.view(), name);
                })) {
                uses.complete = false;
                uses.left = false;
                ++uses.unread;
            }
        }
    }

    void read(std::uint32_t file) {
        const auto& record = *snap_.files()[file];
        const FileText text(scan_, record.path);
        if (!text.present()) {
            return;
        }
        if (core::hash128(text.view()) != record.content) {
            leave(record.language(), text);
            return;
        }
        const auto held = record.extracted->full(); // of thousands of files: none is kept
        const auto& facts = *held;
        std::map<std::uint32_t, std::uint32_t> nodes{
            {analysis::extract::kNone, snap_.file_node(file)}}; // by definition
        for (const auto each : snap_.rows_of_file(file)) {
            nodes.emplace(snap_.row_def(each), snap_.row_node(each));
        }
        for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
            const auto name = facts.str(facts.refs.name[i]);
            const auto named = by_name_.find(name);
            const auto scope = nodes.find(facts.refs.enclosing[i]);
            if (named == by_name_.end() || facts.refs.keyword_owner(i) != nullptr ||
                scope == nodes.end() || explained(snap_, file, facts, scope->second, i)) {
                continue;
            }
            const auto range = facts.refs.range[i];
            const auto at = identifier_in(text.view(), range.bytes, name);
            const NameUse use{file, at.begin, at.end, range.start_line,
                              line_at(text.view(), at.begin)};
            const bool attribute = facts.refs.context[i] == RefContext::decorate;
            bool told = false; // for one of those that are renamed together
            for (const auto k : named->second) {
                const NamedElsewhere& each = asked_[k];
                if (record.language() == each.language ? attribute && name == each.brief
                                                       : speaks_of(each, record.language(), name)) {
                    add(each, name, use, told);
                    told = scan_.as_one;
                }
            }
        }
    }

    /// `told`: another has the place already.
    void add(const NamedElsewhere& each, std::string_view name, const NameUse& use, bool told) {
        NameUses& uses = out_[each.at];
        const bool here = name == each.brief; // `[Audit]`, a use like any other in its language
        uses.accessors = uses.accessors || (!here && !is_given(each, name));
        if (told) {
            return;
        }
        if ((here ? uses.unexplained : uses.elsewhere).size() >= scan_.limit) {
            uses.more = true;
            return;
        }
        if (here) {
            uses.unexplained.push_back(use);
            return;
        }
        uses.elsewhere.push_back(use);
    }

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    const std::vector<NamedElsewhere>& asked_;
    std::span<NameUses> out_;
    std::map<std::string_view, std::vector<std::size_t>> by_name_; // positions in asked_
    std::map<std::string_view, bool> wanted_;                      // by language
};

} // namespace

void uses_elsewhere(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                    const NameScan& scan, std::span<NameUses> out) {
    if (const auto asked = named_elsewhere(snap, nodes); !asked.empty()) {
        UsesElsewhere(snap, scan, asked, out).run();
    }
}

bool by_accessor(const IndexSnapshot& snap, const analysis::extract::FileFacts& facts,
                 std::uint32_t ref, Row target) {
    return accessor_name(snap, facts.language, facts.str(facts.refs.name[ref]), target);
}

std::vector<ReferenceSite> accessor_sites(const IndexSnapshot& snap, std::uint32_t node,
                                          FileRefs* read) {
    const auto row = snap.graph().ref(node).row;
    if (row == kNoIndex) {
        return {};
    }
    auto out = alias_sites(snap, node, read);
    std::erase_if(out, [&](const ReferenceSite& site) {
        return !accessor_name(snap, snap.files()[site.file]->language(), site.as, row);
    });
    // `getSize()` that overrides the property, and the one that this overrides.
    const auto add = [&](const std::vector<QueryEdge>& edges) {
        for (const QueryEdge& e : edges) {
            const Row other = snap.graph().ref(e.node).row;
            const auto name = snap.symbols().name(other);
            if (!accessor_name(snap, snap.symbols().language(other), name, row)) {
                continue;
            }
            const auto file = snap.row_file(other);
            const auto& at =
                snap.files()[file]->extracted->facts().defs.name_range[snap.row_def(other)];
            out.push_back({.file = file,
                           .begin = at.bytes.begin,
                           .end = at.bytes.end,
                           .certain = e.candidates == 0,
                           .source = e.node,
                           .line = at.start_line,
                           .as = std::string(name)});
        }
    };
    add(snap.graph().entity_in(node, EdgeKind::overrides));
    add(snap.graph().entity_out(node, EdgeKind::overrides));
    std::ranges::sort(out, {}, [](const ReferenceSite& s) { return std::tie(s.file, s.begin); });
    return out;
}

std::vector<ReferenceSite> family_accessors(const IndexSnapshot& snap, const NameFamily& family) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, ReferenceSite> found;
    FileRefs read(snap); // what a file imports is asked of each: a family may have thousands
    for (const auto node : family.nodes) {
        for (auto& site : accessor_sites(snap, node, &read)) {
            const std::pair place{site.file, site.begin};
            found.try_emplace(place, std::move(site));
        }
    }
    std::vector<ReferenceSite> out;
    std::ranges::move(found | std::views::values, std::back_inserter(out));
    return out;
}

} // namespace ulsp::indexer
