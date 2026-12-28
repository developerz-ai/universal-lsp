#include "engine/index/name_family.hpp"

#include "analysis/extract/file_facts.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/symbol_parts.hpp"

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

/// The bases that the index has not, of the types above a method.
class BasesOutside {
public:
    explicit BasesOutside(const IndexSnapshot& snap) : snap_(snap) {}

    /// Those that may declare the method of row `row`, each once.
    std::vector<std::string> of(Row row) const {
        const auto& facts = facts_of(row);
        const auto def = snap_.row_def(row);
        std::vector<std::string> out;
        if (snap_.symbols().language(row) == "rust") {
            // `impl Trait for Row`: the trait has it, or this does not compile.
            const auto trait = facts.receiver_of(def);
            if (!trait.empty() && overridden_by(snap_, snap_.row_node(row)).empty()) {
                out.emplace_back(trait);
            }
            return out;
        }
        if (!may_answer_a_base(facts, def, snap_.symbols().language(row))) {
            return out;
        }
        const Row type = member_of(snap_, row);
        std::vector<Row> types;
        if (type != SymbolTable::kNoRow) {
            types.push_back(type);
        }
        std::set<Row> seen(types.begin(), types.end());
        for (std::size_t i = 0; i < types.size(); ++i) {
            for (const Row part : parts(types[i])) {
                above(part, seen, types, out);
            }
        }
        if (snap_.symbols().language(row) == "csharp") { // a class's needs the word `override`
            std::erase_if(out, [](std::string_view base) {
                return base.size() < 2 || base[0] != 'I' ||
                       std::isupper(static_cast<unsigned char>(base[1])) == 0;
            });
        }
        return out;
    }

private:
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
    /// any of them.
    std::vector<Row> parts(Row type) const {
        const auto& t = snap_.symbols();
        std::vector<Row> out;
        for (const Row row : snap_.exact(t.name(type))) {
            if (t.qualified_name(row) == t.qualified_name(type) &&
                t.language(row) == t.language(type) && analysis::graph::names_type(t.kind[row])) {
                out.push_back(row);
            }
        }
        return out;
    }

    /// Adds the types that `type` names as its bases to `types`, and to `out` those that are
    /// not here.
    void above(Row type, std::set<Row>& seen, std::vector<Row>& types,
               std::vector<std::string>& out) const {
        std::set<std::string_view> known;
        for (const QueryEdge& e : snap_.graph().out(snap_.row_node(type))) {
            const Row base = snap_.graph().ref(e.node).row;
            const auto kind = analysis::graph::certain_of(e.kind);
            if (base == kNoIndex || (kind != EdgeKind::extends && kind != EdgeKind::implements)) {
                continue;
            }
            known.insert(snap_.symbols().name(base));
            if (seen.insert(base).second) {
                types.push_back(base);
            }
        }
        const auto& facts = facts_of(type);
        const auto def = snap_.row_def(type);
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            const auto name = facts.str(facts.refs.name[r]);
            if (facts.refs.context[r] == RefContext::inherit && facts.refs.enclosing[r] == def &&
                !known.contains(name) && !declares_nothing(name) &&
                std::ranges::find(out, name) == out.end()) {
                out.emplace_back(name);
            }
        }
    }

    const IndexSnapshot& snap_;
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
        linked(attribute_above(snap, out.nodes[i]));
        linked(attribute_below(snap, out.nodes[i]));
    }
    const BasesOutside bases(snap);
    for (const auto each : out.nodes) {
        const auto twins = g.entity(each);
        out.together.insert(out.together.end(), twins.begin(), twins.end());
        const auto row = g.ref(each).row;
        for (const auto& part : other_parts(snap, row, scan)) {
            if (part.proven) {
                out.together.push_back(snap.row_node(part.row));
            }
        }
        const auto unseen = bases.of(row);
        const bool said = says_it_overrides(snap, each) && overridden_by(snap, each).empty();
        if (said || !unseen.empty()) {
            out.outside.push_back({each, unseen.empty() ? std::string{} : unseen.front(),
                                   said || snap.symbols().language(row) == "rust"});
        }
    }
    std::ranges::sort(out.together);
    const auto again = std::ranges::unique(out.together);
    out.together.erase(again.begin(), again.end());
    return out;
}

NameUses family_uses(const IndexSnapshot& snap, const NameFamily& family, const NameScan& scan) {
    auto each = unexplained_uses(snap, family.nodes, scan);
    NameUses out = std::move(each.front());
    constexpr std::array lists{&NameUses::unexplained, &NameUses::along,  &NameUses::again,
                               &NameUses::taken,       &NameUses::quoted, &NameUses::aliases,
                               &NameUses::elsewhere};
    for (std::size_t i = 1; i < each.size(); ++i) {
        for (const auto list : lists) {
            std::ranges::move(each[i].*list, std::back_inserter(out.*list));
        }
        out.more = out.more || each[i].more;
        if (!each[i].complete) { // one that is says nothing of why another is not
            out.left = each[i].left && (out.complete || out.left);
            out.complete = false;
        }
        out.unread = std::max(out.unread, each[i].unread);
        out.accessors = out.accessors || each[i].accessors;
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
    out.reserve(found.size());
    for (auto& [place, site] : found) {
        out.push_back(std::move(site));
    }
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
    out.reserve(found.size());
    for (auto& [place, site] : found) {
        out.push_back(std::move(site));
    }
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

bool names_two(const IndexSnapshot& snap, std::uint32_t file, std::uint32_t begin) {
    const auto& record = *snap.files()[file];
    if (record.is_config() || record.language() != "ruby") {
        return false;
    }
    const auto& facts = record.extracted->facts();
    const auto& refs = facts.refs;
    const auto names_its_class = [&](std::uint32_t r) {
        const auto def = refs.enclosing[r];
        return refs.range[r].bytes.begin == begin && refs.context[r] == RefContext::association &&
               def != analysis::extract::kNone && facts.defs.name_range[def].bytes.begin == begin;
    };
    return delegator_at(facts, begin) != analysis::extract::kNone ||
           std::ranges::any_of(
               std::views::iota(std::uint32_t{0}, static_cast<std::uint32_t>(refs.size())),
               names_its_class);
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
