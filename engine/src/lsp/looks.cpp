#include "lsp/looks.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/definitions_around.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <utility>

namespace ulsp::lsp::detail {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::extract::Span;
using analysis::extract::StrRef;
using analysis::extract::to_string;

namespace {

std::string joined(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (const auto part : parts) {
        out.append(part).push_back('\n');
    }
    return out;
}

/// The function whose call runs the code at `at`, which is in definition `def`; kNone: that runs
/// with the file, as the body of a class does, and the default of a parameter.
std::uint32_t run_by(const FileFacts& facts, std::uint32_t at, std::uint32_t def) {
    while (def != kNone && (!analysis::extract::callable(facts.defs.kind[def]) ||
                            at < facts.defs.signature[def].end)) {
        def = facts.defs.parent[def];
    }
    return def;
}

/// A statement that says what a name of the file is: an import, or a definition.
struct Binder {
    std::string_view name; // "*": whatever the module has
    std::string said;
    std::uint32_t begin = 0;
    std::uint32_t runs = kNone; // run_by() of where it stands
    Span seen{};                // by the code there alone; empty: by all of the file
    bool member = false;        // of a type, in which one of a name takes no other's place
};

/// In the order of the text.
std::vector<Binder> binders(const FileFacts& facts) {
    std::vector<Binder> out;
    const auto& im = facts.imports;
    const auto& defs = facts.defs;
    out.reserve(im.bound_names.size() + defs.size());
    const analysis::extract::DefinitionsAround around(defs);
    const auto full_name = [&](std::uint32_t def) {
        return def == kNone ? std::string_view{} : facts.str(defs.qualified_name[def]);
    };
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            const auto name = facts.str(im.bound_names[k]);
            const auto seen = im.bound_visible[k];
            const auto in = seen.empty() ? kNone : around.at(seen.begin);
            // `import store.tills` binds `store`; Python's `*` and Go's `.` any name at all.
            out.push_back(
                {.name = name == "." ? "*" : name.substr(0, name.find('.')),
                 .said = joined({facts.str(im.spec[i]), name, facts.str(im.exported_names[k]),
                                 std::to_string(im.conditional[i]), full_name(in)}),
                 .begin = im.range[i].bytes.begin,
                 .runs = run_by(facts, im.range[i].bytes.begin, in),
                 .seen = seen});
        }
    }
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto up = defs.parent[d];
        const auto kind = defs.kind[d];
        out.push_back({.name = facts.str(defs.name[d]),
                       .said = joined({full_name(d), to_string(kind), facts.str(defs.type[d]),
                                       facts.called_with(d), facts.receiver_of(d)}),
                       .begin = defs.range[d].bytes.begin,
                       .runs = run_by(facts, defs.range[d].bytes.begin, up),
                       .seen = analysis::extract::seen_within(facts, d),
                       .member = kind == DefKind::method || kind == DefKind::field ||
                                 (up != kNone && analysis::extract::names_type(defs.kind[up]))});
    }
    std::ranges::stable_sort(out, {}, &Binder::begin);
    return out;
}

/// `digest` and one more number.
std::uint64_t with(std::uint64_t digest, std::uint64_t number) {
    const auto bytes = std::bit_cast<std::array<char, 2 * sizeof(std::uint64_t)>>(
        std::array<std::uint64_t, 2>{digest, number});
    return core::hash64({bytes.data(), bytes.size()});
}

} // namespace

WrittenNames names_used(const FileFacts& facts) {
    WrittenNames out;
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

Said said_by(const FileFacts& facts, const WrittenNames& used, const WrittenNames& known) {
    Said out;
    const auto say = [&](std::initializer_list<std::string_view> parts) {
        out.of_names.push_back(joined(parts));
    };
    const auto full_name = [&](std::uint32_t def) {
        return def == kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[def]);
    };
    say({facts.package});
    // What sorts the imports changes nothing: of each name alone the order counts.
    std::map<std::string_view, std::size_t> above;
    for (const Binder& each : binders(facts)) {
        if (each.member && used.contains(each.name)) {
            say({each.said});
        } else if (each.name == "*" || used.contains(each.name)) {
            say({each.said, std::to_string(above[each.name]++), std::to_string(above["*"])});
        }
    }
    std::ranges::sort(out.of_names);
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (im.bound_count[i] == 0) {
            out.whole.insert(facts.str(im.spec[i]));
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

Stretches::Stretches(std::span<const Span> spans) {
    rows_.reserve(spans.size());
    for (std::uint32_t i = 0; i < spans.size(); ++i) {
        rows_.push_back({spans[i], i});
    }
    std::ranges::stable_sort(rows_, {}, [](const Row& each) { return each.span.begin; });
    for (std::uint32_t i = 0; i < rows_.size(); ++i) {
        auto outer = i;
        while (outer != 0 && rows_[outer - 1].span.end <= rows_[i].span.begin) {
            outer = rows_[outer - 1].outer;
        }
        rows_[i].outer = outer;
    }
}

std::vector<std::uint32_t> Stretches::around(std::uint32_t at) const {
    std::vector<std::uint32_t> out;
    const auto after =
        std::ranges::upper_bound(rows_, at, {}, [](const Row& each) { return each.span.begin; });
    for (auto i = static_cast<std::size_t>(after - rows_.begin()); i != 0; i = rows_[i - 1].outer) {
        if (at < rows_[i - 1].span.end) {
            out.push_back(rows_[i - 1].row);
        }
    }
    std::ranges::sort(out);
    return out;
}

Looks::Looks(const FileFacts& facts, Ordinal ordinal)
    : facts_(facts), ordinal_(std::move(ordinal)), blocks_(facts.namespace_directives->scope) {
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        refs_[facts.written(r)].push_back(r);
    }
    for (std::uint32_t b = 0; b < facts.bindings.size(); ++b) {
        bindings_[{facts.str(facts.bindings.name[b]), facts.bindings.scope[b]}].push_back(b);
    }
    std::map<std::string_view, std::vector<Span>> seen;
    for (const Binder& each : binders(facts)) {
        if (each.member) {
            continue;
        }
        Binders& of_name = bound_[each.name];
        const auto number = of_name.count++;
        if (each.seen.empty()) {
            auto& those = of_name.everywhere[each.runs];
            those.emplace_back(each.begin, with(those.empty() ? 0 : those.back().second, number));
            of_name.all = with(of_name.all, number);
        } else {
            of_name.in_blocks.push_back({number, each.begin, each.runs});
            seen[each.name].push_back(each.seen);
        }
    }
    for (const auto& [name, spans] : seen) {
        bound_[name].seen = Stretches(spans);
    }
}

void Looks::each(
    std::string_view name,
    const std::function<void(std::uint32_t ref, const std::string& look)>& visit) const {
    const auto& refs = facts_.refs;
    const auto those = refs_.find(name);
    if (those == refs_.end()) {
        return;
    }
    for (const auto r : those->second) {
        if (refs.keyword_owner(r) == nullptr) {
            visit(r, of(r));
        }
    }
}

bool Looks::tells(std::uint32_t ref) const {
    const auto& refs = facts_.refs;
    return facts_.str(refs.receiver[ref]) != "?" || refs.receiver_type[ref].length != 0;
}

std::string Looks::of(std::uint32_t ref) const {
    const auto& refs = facts_.refs;
    const auto& defs = facts_.defs;
    const auto in = refs.enclosing[ref];
    const auto receiver = facts_.str(refs.receiver[ref]);
    const auto first = receiver.empty() ? facts_.written(ref) : receiver;
    return joined({in == kNone ? "" : facts_.str(defs.qualified_name[in]),
                   in == kNone ? "" : to_string(defs.kind[in]),
                   std::to_string(in == kNone ? 0
                                  : ordinal_  ? ordinal_(in)
                                              : defs.ordinal[in]),
                   to_string(refs.context[ref]), receiver,
                   std::to_string(refs.receiver_is_path[ref]), facts_.str(refs.receiver_type[ref]),
                   std::to_string(static_cast<unsigned>(refs.receiver_via[ref])),
                   std::to_string(refs.mixin[ref]),
                   std::to_string(facts_.arity->passes(ref).value_or(UINT8_MAX)), given(ref),
                   held(first, ref), bound(first, ref),
                   blocks_around(refs.range[ref].bytes.begin)});
}

/// What call `ref` passes, where its language tells functions of one name apart by that: Swift's
/// labels, the types of C++.
std::string Looks::given(std::uint32_t ref) const {
    const auto& cpp = *facts_.cpp;
    const auto rows = std::ranges::equal_range(cpp.argument_call, ref);
    std::string out;
    for (auto row = rows.begin(); row != rows.end(); ++row) {
        const auto at = static_cast<std::size_t>(row - cpp.argument_call.begin());
        out.append(facts_.str(cpp.argument_type[at])).push_back(';');
    }
    return out;
}

/// The type of variable `name` where `ref` stands.
std::string_view Looks::held(std::string_view name, std::uint32_t ref) const {
    const auto in = facts_.refs.enclosing[ref];
    std::vector<std::uint32_t> rows; // of the scopes that a name there is looked up in
    for (auto scope = in;; scope = facts_.defs.parent[scope]) {
        if (const auto here = bindings_.find({name, scope}); here != bindings_.end()) {
            rows.insert(rows.end(), here->second.begin(), here->second.end());
        }
        if (scope == kNone) {
            break;
        }
    }
    if (rows.empty()) {
        return {};
    }
    std::ranges::sort(rows);
    const auto seen = facts_.binding_at(rows, in, facts_.refs.range[ref].bytes.begin);
    return seen.row       ? facts_.str(facts_.bindings.type[*seen.row])
           : seen.visible ? "?"
                          : std::string_view{};
}

/// Which statements say what the first name of `path` is where `ref` stands, and which of them
/// have run by then: Python's `f()` between `from a import f` and `from b import f` is a's.
std::string Looks::bound(std::string_view path, std::uint32_t ref) const {
    const auto end = std::ranges::find_if_not(path, analysis::extract::name_byte);
    const auto at = facts_.refs.range[ref].bytes.begin;
    const auto runs = run_by(facts_, at, facts_.refs.enclosing[ref]);
    std::string out;
    for (const auto name : {std::string_view(path.begin(), end), std::string_view("*")}) {
        if (const auto found = bound_.find(name); found != bound_.end()) {
            const Binders& those = found->second;
            std::uint64_t run = 0; // which of them have
            if (const auto same = those.everywhere.find(runs); same != those.everywhere.end()) {
                const auto after = std::ranges::lower_bound(
                    same->second, at, {}, &std::pair<std::uint32_t, std::uint64_t>::first);
                run = after == same->second.begin() ? 0 : std::prev(after)->second;
            }
            out += std::to_string(those.all) + '<' + std::to_string(run);
            for (const auto i : those.seen.around(at)) {
                const auto& each = those.in_blocks[i];
                out += ' ' + std::to_string(each.number);
                out += each.runs == runs && each.begin < at ? "<" : "";
            }
        }
        out += ';';
    }
    return out;
}

/// What the blocks around `at` run on: Kotlin's `with(till) { open() }`. In C++ the namespaces
/// that are used there.
std::string Looks::blocks_around(std::uint32_t at) const {
    std::string out;
    const auto begin = [](const analysis::extract::Range& range) { return range.bytes.begin; };
    const auto& blocks = *facts_.namespace_directives;
    const auto& refs = facts_.refs;
    for (const auto b : blocks_.around(at)) {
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

} // namespace ulsp::lsp::detail
