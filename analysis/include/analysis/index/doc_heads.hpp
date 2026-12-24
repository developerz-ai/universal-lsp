// What the definitions of a file are documented to do: the first words of each doc comment,
// which search matches and an answer shows. Whoever holds the files' facts holds these, and
// the symbol table asks for them: two copies of every comment were a tenth of a cache.
#ifndef ULSP_ANALYSIS_INDEX_DOC_HEADS_HPP
#define ULSP_ANALYSIS_INDEX_DOC_HEADS_HPP

#include "analysis/extract/file_facts.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::index {

class DocHeads {
public:
    DocHeads() = default;
    virtual ~DocHeads() = default;
    DocHeads(const DocHeads&) = delete;
    DocHeads& operator=(const DocHeads&) = delete;
    DocHeads(DocHeads&&) = delete;
    DocHeads& operator=(DocHeads&&) = delete;

    /// Of the file at `path`: one a definition, in their order, "" for one without a doc; or
    /// none at all when no definition has one, or there is no such file. Read anew by each
    /// call: ask once for a file (DocReader).
    virtual std::vector<std::string> doc_heads(std::string_view path) const = 0;
};

/// Those of `facts`, read from the text they were extracted from.
std::vector<std::string> doc_heads_of(const extract::FileFacts& facts, std::string_view text);

} // namespace ulsp::analysis::index

#endif // ULSP_ANALYSIS_INDEX_DOC_HEADS_HPP
