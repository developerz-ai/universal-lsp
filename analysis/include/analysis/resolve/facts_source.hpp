// A file's facts as the resolver holds them, in two parts. The *surface* —
// definitions, imports, bindings, test markers, and inheritance references —
// is what another file's lookup and the graph's nodes read. A source that
// keeps its facts encoded can decode other references and literals only while
// resolving the file itself (docs/engine/performance.md).
#ifndef ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP
#define ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP

#include "analysis/extract/file_facts.hpp"

#include <memory>
#include <string_view>

namespace ulsp::analysis::resolve {

/// The native resolver uses definition and import spans to scope these imports.
inline bool uses_scoped_namespace_imports(std::string_view language) noexcept {
    return language == "csharp" || language == "php";
}

class FactsSource {
public:
    FactsSource() = default;
    virtual ~FactsSource() = default;
    FactsSource(const FactsSource&) = delete;
    FactsSource& operator=(const FactsSource&) = delete;
    FactsSource(FactsSource&&) = delete;
    FactsSource& operator=(FactsSource&&) = delete;

    /// Includes definition identities, imports, and inheritance rows in `refs`.
    /// A cached surface may omit presentation coordinates and full-file references.
    /// Use `full()` for complete facts. The same object for the source's life.
    virtual const extract::FileFacts& surface() const = 0;

    /// Every column. The pointer owns what it points at: a source may decode
    /// it for the caller alone.
    virtual std::shared_ptr<const extract::FileFacts> full() const = 0;
};

/// Facts already in memory: surface and full are the facts themselves.
std::shared_ptr<const FactsSource> in_memory(std::shared_ptr<const extract::FileFacts> facts);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP
