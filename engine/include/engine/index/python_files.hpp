// The Python modules of an index, for who asks what a name of one means: the rule is the
// resolver's own (analysis/resolve/python_bound.hpp), so a rename and an editor's jump say what the
// edges do.
#ifndef ULSP_ENGINE_INDEX_PYTHON_FILES_HPP
#define ULSP_ENGINE_INDEX_PYTHON_FILES_HPP

#include "analysis/resolve/python_bound.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::indexer {

/// Keeps what it was asked: one for all the questions about the names of a file.
class PythonFiles final : public analysis::resolve::PythonModules {
public:
    /// `own`: the file that asks, whose text now says `facts`, which outlive this.
    PythonFiles(const IndexSnapshot& snap, std::uint32_t own,
                const analysis::extract::FileFacts& facts)
        : snap_(snap), own_(own), facts_(facts) {}

    const analysis::extract::FileFacts* facts(std::uint32_t file) override;
    std::string_view path(std::uint32_t file) override;
    std::optional<std::uint32_t> at(std::string_view path) override;

    /// What the bare name of an annotation, reference `ref` of the file that asks, is where that
    /// stands, if the module has another by it in the end. Python up to 3.13 reads an annotation
    /// where it stands; from 3.14 on, below `from __future__ import annotations`, in quotes and in
    /// a stub it is read once the module is there. Which of them runs a file no file says. Nothing
    /// for any other reference, and where both find the same. `text`: that of the file.
    std::optional<analysis::resolve::PythonBound> read_early(std::string_view text,
                                                             std::uint32_t ref);

private:
    const IndexSnapshot& snap_;
    std::uint32_t own_;
    const analysis::extract::FileFacts& facts_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_PYTHON_FILES_HPP
