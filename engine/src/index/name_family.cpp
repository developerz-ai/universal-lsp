#include "engine/index/name_family.hpp"

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/type_hints.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/base_names.hpp"
#include "index/code_halves.hpp"
#include "index/contracts.hpp"
#include "index/delegates.hpp"
#include "index/file_now.hpp"
#include "index/name_kin.hpp"
#include "index/name_subject.hpp"
#include "index/shape_kin.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::RefContext;
using analysis::extract::Visibility;
using analysis::graph::EdgeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;
namespace modifier = analysis::extract::modifier;

namespace {

template <std::size_t N>
bool one_of(std::string_view word, const std::array<std::string_view, N>& words) {
    return std::ranges::find(words, word) != words.end();
}

/// The bases every type has, and those that declare nothing a program calls by name.
bool declares_nothing(std::string_view base) {
    constexpr std::array<std::string_view, 5> names{"object", "Object", "ABC", "Protocol",
                                                    "Generic"};
    return one_of(base, names);
}

/// The bases that the index has not, of the types above a method. A family is asked about as a
/// whole, and what a type names is looked up once for all of it.
class BasesOutside {
public:
    explicit BasesOutside(const IndexSnapshot& snap) : snap_(snap) {}

    /// The nearest that may declare the method of row `row`, "" for none.
    std::string_view of(Row row) {
        const auto& facts = facts_of(row);
        const auto def = snap_.row_def(row);
        if (snap_.symbols().language(row) == "rust") {
            // `impl Trait for Row`: the trait has it, a type and a constant too, or this does not
            // compile.
            const auto above = snap_.graph().entity_out(snap_.row_node(row), EdgeKind::overrides);
            const bool module = facts.defs.kind[def] == analysis::extract::DefKind::module;
            return above.empty() && !module ? facts.receiver_of(def) // else what `#[path]` names
                                            : std::string_view{};
        }
        const Row its_enum = enum_around(snap_.symbols(), row);
        const Row type = its_enum != SymbolTable::kNoRow ? its_enum : member_of(snap_, row);
        if (type == SymbolTable::kNoRow ||
            !may_answer_a_base(facts, def, snap_.symbols().language(row))) {
            return {};
        }
        std::vector<Row> types{type};
        std::set<Row> seen{type};
        for (std::size_t i = 0; i < types.size(); ++i) {
            const Named& named = named_by(types[i]);
            if (!named.outside.empty()) {
                return named.outside;
            }
            std::ranges::copy_if(named.here, std::back_inserter(types),
                                 [&](Row base) { return seen.insert(base).second; });
        }
        return {};
    }

private:
    /// What a type names as its bases.
    struct Named {
        std::vector<Row> here;
        std::string_view outside; // the first that is not
    };

    const analysis::extract::FileFacts& facts_of(Row row) const {
        return snap_.files()[snap_.row_file(row)]->extracted->facts();
    }

    /// Whether a method with no word for it can be one of a base: what is private or static is
    /// not, where the language keeps to that, and Kotlin asks for the word.
    static bool may_answer_a_base(const analysis::extract::FileFacts& facts, std::uint32_t def,
                                  std::string_view language) {
        constexpr std::array<std::string_view, 4> compiled{"java", "csharp", "cpp", "scala"};
        const auto name = facts.str(facts.defs.name[def]);
        const auto visibility = facts.defs.visibility[def];
        const bool open_private = language == "python" || language == "cpp" || language == "ruby";
        const bool own = name.starts_with('#') ||
                         (language == "python" && name.starts_with("__") && !name.ends_with("__"));
        return language != "kotlin" && !own && analysis::extract::callable(facts.defs.kind[def]) &&
               (open_private || visibility != Visibility::private_) &&
               ((facts.defs.modifiers[def] & modifier::static_) == 0 ||
                !one_of(language, compiled));
    }

    /// The definitions that may be of one type with `type`: a partial class names its bases in
    /// any of them. What another module calls the same is another, and its bases are not here.
    std::vector<Row> parts(Row type) const {
        const auto& t = snap_.symbols();
        const bool alone = files_are_modules(t.language(type));
        std::vector<Row> out{type};
        for (const Row row : snap_.exact(t.name(type))) {
            if (row != type && analysis::graph::names_type(t.kind[row]) &&
                (!alone || snap_.row_file(row) == snap_.row_file(type)) &&
                SymbolParts::possible(snap_, type, row)) {
                out.push_back(row);
            }
        }
        return out;
    }

    const Named& named_by(Row type) {
        const auto& t = snap_.symbols();
        const auto [known, fresh] = named_.try_emplace(type);
        Named& out = known->second;
        for (const Row part : fresh ? parts(type) : std::vector<Row>{}) {
            std::set<Row> here;
            std::multiset<std::string_view> linked;
            for (const QueryEdge& e : snap_.graph().out(snap_.row_node(part))) {
                const Row base = snap_.graph().ref(e.node).row;
                const auto kind = analysis::graph::certain_of(e.kind);
                if (base != kNoIndex &&
                    (kind == EdgeKind::extends || kind == EdgeKind::implements) &&
                    here.insert(base).second) {
                    linked.insert(t.name(base));
                    out.here.push_back(base);
                }
            }
            const auto& written = written_in(snap_.row_file(part))[snap_.row_def(part)];
            for (const auto name : not_linked(written, std::move(linked))) {
                if (out.outside.empty() && may_declare(name, t.language(part))) {
                    out.outside = name;
                }
            }
        }
        return out;
    }

    /// Whether a method without a word for it may be one of `base`: in C# a class's needs the word
    /// `override`.
    static bool may_declare(std::string_view base, std::string_view language) {
        return !declares_nothing(base) &&
               (language != "csharp" || (base.size() > 1 && base[0] == 'I' &&
                                         std::isupper(static_cast<unsigned char>(base[1])) != 0));
    }

    WrittenBases& written_in(std::uint32_t file) {
        const auto [known, fresh] = written_.try_emplace(file);
        if (fresh) {
            known->second = written_bases(snap_.files()[file]->extracted->facts());
        }
        return known->second;
    }

    const IndexSnapshot& snap_;
    std::map<Row, Named> named_;                    // by type
    std::map<std::uint32_t, WrittenBases> written_; // by file
};

/// Whether `node`'s definition has the word `override`.
bool says_it_overrides(const IndexSnapshot& snap, std::uint32_t node) {
    return std::ranges::any_of(snap.graph().entity(node), [&](std::uint32_t twin) {
        const auto& ref = snap.graph().ref(twin);
        const auto& defs = snap.files()[ref.file]->extracted->surface().defs;
        return (defs.modifiers[snap.row_def(ref.row)] & modifier::override_) != 0;
    });
}

/// `Shop::LineItem` and `shop/line_item`, one way for both: `shop/lineitem`.
std::string spelled_alike(std::string_view path_or_constant) {
    std::string out;
    for (std::size_t i = 0; i < path_or_constant.size(); ++i) {
        if (path_or_constant.substr(i).starts_with("::")) {
            out += '/';
            ++i;
        } else if (path_or_constant[i] != '_') {
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(path_or_constant[i])));
        }
    }
    return out;
}

/// Whether the last directories of `directory` are as `glob`, whose `*` is any one: `app/*`.
bool ends_as(std::string_view directory, std::string_view glob) {
    const auto last = [](std::string_view& path) {
        const auto cut = path.rfind('/');
        const auto name = path.substr(cut == std::string_view::npos ? 0 : cut + 1);
        path = path.substr(0, cut == std::string_view::npos ? 0 : cut);
        return name;
    };
    while (!glob.empty()) {
        const auto wanted = last(glob);
        const auto name = last(directory);
        if (name.empty() || (wanted != "*" && wanted != name)) {
            return false;
        }
    }
    return true;
}

/// `all`, without the places that `told` has: `b.step()` is open for the one method it may be,
/// and proven for the other.
void leave_told(std::vector<NameUse>& all,
                const std::set<std::pair<std::uint32_t, std::uint32_t>>& told) {
    std::erase_if(all, [&](const NameUse& use) { return told.contains({use.file, use.begin}); });
}

} // namespace

NameFamily name_family(const IndexSnapshot& snap, std::uint32_t node, const NameScan& scan) {
    const auto& g = snap.graph();
    NameFamily out{.nodes = {node}, .together = {}, .outside = {}};
    if (g.ref(node).row == kNoIndex) {
        return out;
    }
    const auto& t = snap.symbols();
    const auto name = t.name(g.ref(node).row);
    const MembersOfKin kin(snap, name);
    const Delegates delegates(snap, scan);
    std::set<std::uint32_t> seen{g.canonical(node)};
    for (std::size_t i = 0; i < out.nodes.size(); ++i) {
        const auto linked = [&](const std::vector<QueryEdge>& edges) {
            for (const QueryEdge& e : edges) {
                // Java's `getSize()` overrides Kotlin's `size`: named after it, and not like it.
                // What to write there accessor_sites() leaves to who asked.
                if (certain(e) && t.name(g.ref(e.node).row) == name &&
                    seen.insert(g.canonical(e.node)).second) {
                    out.nodes.push_back(e.node);
                }
            }
        };
        linked(g.entity_out(out.nodes[i], EdgeKind::overrides));
        linked(g.entity_in(out.nodes[i], EdgeKind::overrides));
        linked(kin.of(out.nodes[i]));
        linked(delegates.of(out.nodes[i]));
        linked(code_halves(snap, out.nodes[i]));
    }
    std::vector<Row> rows;
    rows.reserve(out.nodes.size());
    std::ranges::transform(out.nodes, std::back_inserter(rows),
                           [&](std::uint32_t each) { return g.ref(each).row; });
    for (const auto& parts : other_parts(snap, rows, scan)) {
        for (const auto& part : parts) {
            if (part.proven) {
                out.together.push_back(snap.row_node(part.row));
            }
        }
    }
    BasesOutside bases(snap);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto each = out.nodes[i];
        const auto twins = g.entity(each);
        out.together.insert(out.together.end(), twins.begin(), twins.end());
        auto contract = std::string(contract_of(snap, rows[i]));
        contract = contract.empty() ? delegates.outside(each) : contract;
        const auto unseen = contract.empty() ? bases.of(rows[i]) : std::string_view(contract);
        const bool said = says_it_overrides(snap, each) && overridden_by(snap, each).empty() &&
                          !kin.stands_for_another(each);
        if (said || !unseen.empty()) {
            out.outside.push_back({each, std::string(unseen),
                                   said || !contract.empty() || t.language(rows[i]) == "rust"});
        }
    }
    std::ranges::sort(out.together);
    const auto again = std::ranges::unique(out.together);
    out.together.erase(again.begin(), again.end());
    return out;
}

bool take_in(const IndexSnapshot& snap, NameFamily& family,
             std::span<const std::uint32_t> definitions, const NameScan& scan) {
    bool more = false;
    for (const auto node : definitions) {
        if (std::ranges::binary_search(family.together, node)) {
            continue;
        }
        more = true;
        auto its = name_family(snap, node, scan);
        std::ranges::copy_if(its.nodes, std::back_inserter(family.nodes), [&](std::uint32_t each) {
            return !std::ranges::binary_search(family.together, each);
        });
        std::ranges::move(its.together, std::back_inserter(family.together));
        std::ranges::move(its.outside, std::back_inserter(family.outside));
        std::ranges::sort(family.together);
        const auto again = std::ranges::unique(family.together);
        family.together.erase(again.begin(), again.end());
    }
    return more;
}

namespace {

/// Leaves out of `places` those where another name of the symbol stands, which no rename of it
/// changes (by_another_name). `certain`: whether one, a ReferenceSite or a NameUse, is.
template <class Place, class Certain>
void leave_renamed(const IndexSnapshot& snap, const NameFamily& family, const NameScan& scan,
                   std::vector<Place>& places, const Certain& certain) {
    // A family may have hundreds, and each is asked of every place.
    const auto named = [&](std::uint32_t node) { return may_have_another_name(snap, node); };
    for (const auto node : family.nodes | std::views::filter(named)) {
        std::vector<ReferenceSite> sites;
        sites.reserve(places.size());
        for (const Place& each : places) {
            sites.push_back({.file = each.file,
                             .begin = each.begin,
                             .end = each.end,
                             .certain = certain(each)});
        }
        const auto renamed = by_another_name(snap, node, sites, scan);
        std::size_t i = 0;
        std::erase_if(places, [&](const Place&) { return renamed[i++]; });
    }
}

} // namespace

NameUses family_uses(const IndexSnapshot& snap, const NameFamily& family, const NameScan& scan) {
    auto each = unexplained_uses(snap, family.nodes, scan);
    NameUses out = std::move(each.front());
    constexpr std::array lists{&NameUses::unexplained, &NameUses::along,    &NameUses::again,
                               &NameUses::taken,       &NameUses::presumed, &NameUses::quoted,
                               &NameUses::aliases,     &NameUses::elsewhere};
    for (std::size_t i = 1; i < each.size(); ++i) {
        for (const auto list : lists) {
            std::ranges::move(each[i].*list, std::back_inserter(out.*list));
        }
        out.more = out.more || each[i].more;
        if (each[i].unread != 0) {
            out.left = each[i].left && (out.unread == 0 || out.left);
        }
        out.complete = out.complete && each[i].complete;
        out.unread = std::max(out.unread, each[i].unread);
        if (each[i].unreadable.size() > out.unreadable.size()) { // the same, but for the languages
            out.unreadable = std::move(each[i].unreadable);
        }
        out.relationship_limited = out.relationship_limited || each[i].relationship_limited;
        out.accessors = out.accessors || each[i].accessors;
    }
    leave_renamed(snap, family, scan, out.taken, [](const NameUse&) { return true; });
    leave_renamed(snap, family, scan, out.unexplained, [](const NameUse&) { return false; });
    if (scan.again) { // whoever writes
        ask_by_shape(snap, family.nodes, scan, out);
    }
    if (each.size() == 1) {
        return out;
    }
    const auto place = [&](const NameUse& use) {
        return std::tie(snap.files()[use.file]->path, use.begin);
    };
    for (const auto list : lists) {
        std::ranges::stable_sort(out.*list, {}, place);
        const auto again = std::ranges::unique(out.*list, {}, place);
        (out.*list).erase(again.begin(), again.end());
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> told;
    for (const auto list : {&NameUses::along, &NameUses::taken}) {
        for (const NameUse& use : out.*list) {
            told.emplace(use.file, use.begin);
        }
    }
    for (const auto node : family.together) {
        const NodeRef& ref = snap.graph().ref(node);
        const auto& defs = snap.files()[ref.file]->extracted->surface().defs;
        told.emplace(ref.file, defs.name_range[snap.row_def(ref.row)].bytes.begin);
    }
    leave_told(out.unexplained, told);
    leave_told(out.again, told);
    for (const auto list : {&NameUses::unexplained, &NameUses::again}) {
        for (const NameUse& use : out.*list) {
            told.emplace(use.file, use.begin);
        }
    }
    leave_told(out.presumed, told);
    return out;
}

std::vector<ReferenceSite> family_sites(const IndexSnapshot& snap, const NameFamily& family,
                                        const NameScan& scan) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, ReferenceSite> found;
    const std::vector<SymbolNodes> together(family.nodes.size(), family.together);
    for (auto& sites : settled_sites(snap, family.nodes, scan, true, together)) {
        for (auto& site : sites) {
            const std::pair place{site.file, site.begin};
            const auto it = found.find(place);
            if (it == found.end()) {
                found.emplace(place, std::move(site));
            } else if (site.certain && !it->second.certain) {
                it->second = std::move(site);
            }
        }
    }
    std::vector<ReferenceSite> out;
    std::ranges::move(found | std::views::values, std::back_inserter(out));
    leave_renamed(snap, family, scan, out, [](const ReferenceSite& site) { return site.certain; });
    return out;
}

std::vector<ReferenceSite> family_accessors(const IndexSnapshot& snap, const NameFamily& family) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, ReferenceSite> found;
    for (const auto node : family.nodes) {
        for (auto& site : accessor_sites(snap, node)) {
            const std::pair place{site.file, site.begin};
            found.try_emplace(place, std::move(site));
        }
    }
    std::vector<ReferenceSite> out;
    std::ranges::move(found | std::views::values, std::back_inserter(out));
    return out;
}

bool says_otherwise(const IndexSnapshot& snap, const NameFamily& family, const ReferenceSite& site,
                    std::string_view text) {
    const auto name = snap.symbols().name(snap.graph().ref(family.nodes.front()).row);
    const auto at = identifier_in(text, {site.begin, site.end}, name);
    const auto written =
        text.substr(std::min<std::size_t>(at.begin, text.size()), at.end - at.begin);
    return written != name &&
           (written != "super" || !std::ranges::binary_search(family.together, site.source));
}

const SharedWords::Words& SharedWords::of(std::uint32_t file) {
    if (const auto known = files_.find(file); known != files_.end()) {
        return known->second;
    }
    Words& out = files_[file];
    FileNow now(snap_, scan_, file);
    const auto* facts = now.facts(); // null: no place of it is proven either
    for (std::uint32_t r = 0; facts != nullptr && r < facts->refs.size(); ++r) {
        const auto& refs = facts->refs;
        const auto at = refs.range[r].bytes.begin;
        const auto def = refs.enclosing[r];
        const bool names_its_class = refs.context[r] == RefContext::association &&
                                     def != analysis::extract::kNone &&
                                     facts->defs.name_range[def].bytes.begin == at;
        if (names_its_class || hands_on(*facts, r)) {
            out.two.insert(at);
        }
        if (facts->str(refs.receiver[r]).starts_with(analysis::extract::kRun)) {
            out.run.emplace(at, facts->str(refs.name[r]));
        }
    }
    return out;
}

bool SharedWords::has(std::uint32_t file, std::uint32_t begin) {
    const auto& record = *snap_.files()[file];
    return !record.is_config() && record.language() == "ruby" && of(file).two.contains(begin);
}

bool SharedWords::runs(std::uint32_t file, std::uint32_t begin, std::string_view name) {
    return of(file).run.contains({begin, std::string(name)});
}

bool loaded_by_its_file(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto* language = snap.languages().find(t.language(row));
    const auto name = t.name(row);
    if (language == nullptr || name.empty() ||
        std::isupper(static_cast<unsigned char>(name.front())) == 0) {
        return false;
    }
    const auto& rules = language->spec().autoload;
    std::string_view path = snap.files()[snap.row_file(row)]->path;
    if (rules.suffix.empty() || !path.ends_with(rules.suffix)) {
        return false;
    }
    path.remove_suffix(rules.suffix.size());
    const auto constant = spelled_alike(t.qualified_name(row));
    for (auto cut = path.find('/'); cut != std::string_view::npos; cut = path.find('/', cut + 1)) {
        const auto directory = path.substr(0, cut);
        if (spelled_alike(path.substr(cut + 1)) == constant &&
            std::ranges::any_of(rules.roots,
                                [&](std::string_view root) { return ends_as(directory, root); })) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::indexer
