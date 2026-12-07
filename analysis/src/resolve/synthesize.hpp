// Edges no reference spells out, bridged from conventions, provenance
// `synthesized`. Rule (ADR 0010): only full pairs — a test whose subject is
// not in the workspace gets no edge, never a dangling half.
//
// Today: test -> subject, by naming (`foo.test.ts` -> `foo.ts`, `test_foo.py`
// -> `foo.py`, `FooTest.java` -> `Foo.java`, `foo_test.go`, `foo_spec.rb`)
// preferring a subject the test imports; and test function -> subject
// function (`test_load` -> `load`, `TestDescribe` -> `describe`). Route ->
// handler and emit -> listen wait for plugin framework rules (slice 17).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_SYNTHESIZE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_SYNTHESIZE_HPP

#include "lookup.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// The subject's base name for a test file's base name; nullopt when the
/// name follows no test convention.
std::optional<std::string> subject_base(std::string_view test_base);

void synthesize_tests(Workspace& ws, FileId file, Lookup& lookup, std::vector<ResolvedEdge>& out);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_SYNTHESIZE_HPP
