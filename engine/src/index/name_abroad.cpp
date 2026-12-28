// A symbol that code of another language uses by its bare name, through a binding that is not
// read: what C links, from Swift's `import CShim`, LuaJIT, `ctypes`, `bun:ffi`, a Zig or a C#
// `extern` (plugins' `receivers.foreign_names`). No edge says so. A place there that can have
// the name, and that nothing explains, is a use nobody explained.
#include "analysis/index/beside_code.hpp"
#include "analysis/resolve/included_text.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <string_view>

namespace ulsp::indexer {

using analysis::extract::Defs;
using analysis::extract::ForeignNames;
using analysis::extract::Visibility;
using analysis::graph::NodeKind;
using analysis::index::SymbolTable;

namespace {

/// Outside every type and function: the constants of an enum are.
bool outside_types(const SymbolTable& t, Row row) {
    const auto kind = t.kind[row];
    if (kind == NodeKind::method || kind == NodeKind::field || kind == NodeKind::module) {
        return false;
    }
    for (Row up = t.parent[row]; up != SymbolTable::kNoRow; up = t.parent[up]) {
        const bool constant = kind == NodeKind::enum_member && t.kind[up] == NodeKind::enum_;
        if (!constant && t.kind[up] != NodeKind::module) {
            return false;
        }
    }
    return true;
}

/// Whether definition `def` of `text` has no code of its own: `extern fn run(n: c_int) void;`,
/// `static extern int run(int n);`, `declare function run(n: number): number`, and the
/// `function run(n) end` that tells an editor of one. It stands for what is defined elsewhere.
bool stands_for_another(const Defs& defs, std::uint32_t def, std::string_view text) {
    if (!analysis::extract::callable(defs.kind[def])) {
        return false;
    }
    auto head = defs.signature[def];
    const auto end = defs.range[def].bytes.end;
    if (const auto name = defs.name_range[def].bytes.end; name > head.end) {
        const auto line = std::min<std::size_t>(text.find('\n', name), end); // below `[DllImport]`
        head = {.begin = name, .end = static_cast<std::uint32_t>(line)};
    }
    auto rest = text.substr(head.end, end - std::min(head.end, end));
    // A head without a body is cut at its first line: what is open there goes on.
    const auto first = text.substr(head.begin, head.end - head.begin);
    if (std::ranges::count(first, '(') > std::ranges::count(first, ')')) {
        const auto close = rest.rfind(')');
        rest.remove_prefix(close == std::string_view::npos ? rest.size() : close + 1);
        return rest.find_first_of("{=") == std::string_view::npos;
    }
    while (!rest.empty() &&
           std::string_view(" \t\r\n;{}").find(rest.front()) != std::string_view::npos) {
        rest.remove_prefix(1);
    }
    return rest.empty() || rest == "end";
}

} // namespace

bool named_abroad(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto* language = snap.languages().find(t.language(row));
    const auto names = language == nullptr ? ForeignNames::none : language->foreign_names();
    if (names == ForeignNames::none || !outside_types(t, row) ||
        analysis::index::in_document(t, row)) {
        return false;
    }
    const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
    const auto visibility = defs.visibility[snap.row_def(row)];
    const bool seen = names == ForeignNames::global ? visibility == Visibility::global
                                                    : visibility != Visibility::file ||
                                                          analysis::resolve::is_header(t.path(row));
    const auto& starts = language->spec().entrypoints.functions; // each program has its `main`
    return seen && std::ranges::find(starts, t.name(row)) == starts.end();
}

bool FileNames::stands_for_another(Row row) {
    if (!analysis::graph::callable(snap_.symbols().kind[row])) {
        return false;
    }
    // That of a file changed since it was indexed may: nothing is explained by it.
    const auto [known, fresh] = stand_ins_.try_emplace(row, true);
    if (!fresh) {
        return known->second;
    }
    const auto file = snap_.row_file(row);
    const auto def = snap_.row_def(row);
    const auto& record = *snap_.files()[file];
    if (file == file_ && content_ == record.content) {
        known->second = indexer::stands_for_another(facts_->defs, def, text_);
    } else if (const auto held = core::MappedFile::read_source_beneath(
                   words_.root(), core::path_from_utf8(record.path));
               held && core::hash128(held.value().view()) == record.content) {
        known->second =
            indexer::stands_for_another(record.extracted->surface().defs, def, held.value().view());
    }
    return known->second;
}

std::optional<NameVerdict> FileNames::abroad_by_facts(const NameSubject& subject,
                                                      std::uint32_t begin) {
    if (const auto named = named_at(begin); !named.empty()) {
        return indexer::stands_for_another(facts_->defs, named.front(), text_)
                   ? NameVerdict::open
                   : NameVerdict::explained;
    }
    const auto ref = reference(subject.name, begin);
    if (!parameters_at(begin).empty() || (ref && facts_->refs.keyword_owner(*ref) != nullptr)) {
        return NameVerdict::explained;
    }
    if (!ref) {
        return std::nullopt;
    }
    // What a certain edge says it is, unless that only stands for the subject.
    const auto scope = facts_->refs.enclosing[*ref];
    const Reach& to = reach(subject, scope);
    if (to.others == 0 || to.others < to.ways) {
        return std::nullopt;
    }
    const auto& t = snap_.symbols();
    const auto out = snap_.graph().out(node_of(scope));
    return std::ranges::any_of(out,
                               [&](const QueryEdge& e) {
                                   const Row row = snap_.graph().ref(e.node).row;
                                   return row != kNoIndex && certain(e) &&
                                          t.name(row) == subject.name && stands_for_another(row);
                               })
               ? NameVerdict::open
               : NameVerdict::explained;
}

NameVerdict FileNames::abroad_by_syntax(std::uint32_t begin, std::uint32_t end) {
    using Kind = Place::Kind;
    switch (syntax().at(begin, end).kind) {
    case Kind::text:
    case Kind::other_name:
    case Kind::local:
    case Kind::label:
        return NameVerdict::explained;
    case Kind::quoted: // `dlsym(lib, "run")`
        return NameVerdict::quoted;
    case Kind::member: // `lib.run()`
    case Kind::path:
    case Kind::key: // `dlopen(path, { run: {} })`
    case Kind::plain:
        return NameVerdict::open;
    }
    return NameVerdict::open;
}

} // namespace ulsp::indexer
