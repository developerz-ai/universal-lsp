#include "engine/index/fixed_names.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "engine/index/name_uses.hpp"
#include "index/name_subject.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

analysis::extract::DefKind kind_of(const IndexSnapshot& snap, Row row) {
    return snap.files()[snap.row_file(row)]->extracted->surface().defs.kind[snap.row_def(row)];
}

/// Whether the language runs `row`, by its name, where an instance of a type is made. The method
/// that a type has itself, JavaScript's `static constructor()`, is none, nor is a function outside
/// every type.
bool constructor(const IndexSnapshot& snap, Row row, Row type) {
    const auto& t = snap.symbols();
    const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
    const auto def = snap.row_def(row);
    const auto* language = snap.languages().find(t.language(row));
    return language != nullptr && analysis::extract::callable(defs.kind[def]) &&
           (defs.modifiers[def] & analysis::extract::modifier::static_) == 0 &&
           (type != SymbolTable::kNoRow ? has_constructors(t.language(type), kind_of(snap, type))
                                        : defs.kind[def] == analysis::extract::DefKind::method) &&
           std::ranges::find(language->constructors(), t.name(row)) !=
               language->constructors().end();
}

} // namespace

bool has_constructors(std::string_view language, analysis::extract::DefKind type) {
    return speech(language) != speech("typescript") || type == analysis::extract::DefKind::class_;
}

std::optional<FixedName> fixed_name(const IndexSnapshot& snap, Row row) {
    // None of a class without a name, a Ruby module, or Swift's `extension String`.
    const Row type = type_of_member(snap, row);
    if (constructor(snap, row, type)) {
        const auto of = type == SymbolTable::kNoRow
                            ? std::string("a constructor")
                            : "the constructor of " + std::string(snap.symbols().name(type));
        return FixedName{.why = "is the language's name for " + of + ", which runs by no other",
                         .type = type};
    }
    if (runs_unnamed(snap, row)) {
        return FixedName{.why = "is run by code that does not write its name (as `a == b` does, or "
                                "what starts a program), and that is not looked for"};
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
