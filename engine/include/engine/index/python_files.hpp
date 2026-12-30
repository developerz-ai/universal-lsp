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

    /// What an annotation, reference `ref` of the file that asks, names where it stands, if one
    /// Python looks it up there and another once the module is read (extract::Annotation), and the
    /// module has another by it in the end: `Till`, or `m.Till` of an `m` that is bound again.
    /// Nothing for any other reference.
    std::optional<analysis::resolve::PythonBound> read_early(std::uint32_t ref);
    /// By which place of the file that asks the code at `at` finds its names bound, as
    /// extract::runs_at() has it, but by all of the module for an annotation. `ref`: the reference
    /// there, if it is one.
    std::uint32_t read_at(std::optional<std::uint32_t> ref, std::uint32_t at,
                          std::uint32_t enclosing);

private:
    /// What code at `place` has by `name` of what a name is bound to there. Of one that a class has
    /// nothing is told: PythonBound::valued.
    analysis::resolve::PythonBound attribute(const analysis::resolve::PythonBound& of,
                                             std::string_view name, std::uint32_t place);

    const IndexSnapshot& snap_;
    std::uint32_t own_;
    const analysis::extract::FileFacts& facts_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_PYTHON_FILES_HPP
