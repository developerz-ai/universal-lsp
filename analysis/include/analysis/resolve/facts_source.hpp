// A file's facts as the resolver holds them, in two parts. The *surface* —
// definitions, imports, bindings, test markers — is what another file's
// lookup and the graph's nodes read, so the resolver keeps it for the file's
// life. References and literals are read only while the file itself is
// resolved, so a source that keeps its facts encoded (the engine's cache)
// decodes them for that call alone: a workspace going live from a cache holds
// no file's references in memory (docs/engine/performance.md).
#ifndef ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP
#define ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP

#include "analysis/extract/file_facts.hpp"

#include <memory>

namespace ulsp::analysis::resolve {

class FactsSource {
public:
    FactsSource() = default;
    virtual ~FactsSource() = default;
    FactsSource(const FactsSource&) = delete;
    FactsSource& operator=(const FactsSource&) = delete;
    FactsSource(FactsSource&&) = delete;
    FactsSource& operator=(FactsSource&&) = delete;

    /// Every column but `refs` and `literals`, which may be empty. The same
    /// object for the source's life.
    virtual const extract::FileFacts& surface() const = 0;

    /// Every column. The pointer owns what it points at: a source may decode
    /// it for the caller alone.
    virtual std::shared_ptr<const extract::FileFacts> full() const = 0;
};

/// Facts already in memory: surface and full are the facts themselves.
std::shared_ptr<const FactsSource> in_memory(std::shared_ptr<const extract::FileFacts> facts);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP
