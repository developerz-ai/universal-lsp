// Which source `explore` shows: the files in the order of what they have, and of those the
// symbols that fit the budget.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SOURCE_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SOURCE_HPP

#include "engine/index/explore_rank.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/budget.hpp"
#include "engine/render/source_block.hpp"

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {

/// Containers (a namespace, a module) span whole files: never their source.
bool container(const analysis::index::SymbolTable& t, indexer::Row row);

/// A symbol that some of the rows of a ranking are.
struct RankedOne {
    indexer::Row row = 0;             // the best of them
    std::vector<std::uint32_t> nodes; // of every place of a container, else its own
};

/// The symbols of `rows`, in their order: the places of a container that several files open
/// (indexer::whole_symbol) are one, wherever the others were ranked.
std::vector<RankedOne> symbols_of(const indexer::IndexSnapshot& snap,
                                  const std::vector<indexer::Row>& rows);

/// Characters a run of lines costs when rendered `<n>\t<text>\n`.
std::size_t run_chars(const render::SourceFile& src, std::uint32_t first, std::uint32_t last);

/// A definition's lines: all of a short one; the head and the last line of a
/// long one (the gap marker says the middle was left out).
std::vector<render::LineRun> body_runs(const analysis::index::SymbolTable& t, indexer::Row row);

struct FileGroup {
    std::uint32_t file = 0;
    /// Holds code the query is about: before a document that only explains it.
    bool code = false;
    /// Of its best symbol, and of all it has: many weak matches are no better than an exact
    /// one, and say which of two files as good comes first.
    double best = 0;
    double sum = 0;
    std::vector<std::size_t> symbols; // indices into the ranking
};

/// The files of what was ranked, the one to show first in front.
std::vector<FileGroup> files_of(const indexer::IndexSnapshot& snap,
                                const std::vector<indexer::RankedSymbol>& ranked);

/// blast_radius (explore_blast.hpp) within `room` characters: the heading, the first symbol's line
/// whatever it takes, the others that fit, and `- +3 more` for those that do not.
std::string fit_blast(const std::string& blast, std::size_t room);

/// The sections of call_sites (explore_sites.hpp) within `room` characters: of each its heading and
/// its last line, and of the places between them those that fit, the first section's first. A
/// last line that says the list is whole is not left under one that is cut: it says that then.
/// The symbols whose sections have no room are named at the end. The first section's two lines
/// are there whatever the room.
std::string fit_uses(const std::string& uses, std::size_t room);

/// The lines of `text` that `room` characters hold, from the top.
std::string fit_lines(const std::string& text, std::size_t room);

/// The symbols whose source is shown, of the files that may be.
class SourceChoice {
public:
    /// `focus`: indices into the ranking of what the query names; empty: it names nothing.
    SourceChoice(const ToolEnv& env, const indexer::ExploreRanking& ranking,
                 std::vector<FileGroup> files, const std::set<std::size_t>& focus);

    /// About how many characters the source of everything the query names takes, with the line
    /// and the fence around each file's.
    std::size_t wanted() const noexcept { return wanted_; }

    /// Chooses within `budget` characters. Focused, the named symbols come first, the best of
    /// them whatever it takes (its block is cut to the budget), code before what stands beside
    /// it; walked neighbours get a quarter of the budget, and only for a question, or when
    /// some query term named nothing.
    void fill(std::size_t budget);

    const std::vector<FileGroup>& files() const noexcept { return files_; }

    const render::SourceFile& source(std::size_t file) const { return sources_.at(file); }

    /// Of files()[file]: indices into the ranking.
    const std::vector<std::size_t>& shown(std::size_t file) const { return shown_.at(file); }

    /// Of all files.
    const std::set<std::size_t>& shown() const noexcept { return shown_rank_; }

private:
    struct Pool {
        std::vector<render::Candidate> candidates;
        std::vector<std::pair<std::size_t, std::size_t>> owner; // (file slot, ranking index)
    };

    void take(const Pool& pool, const std::vector<std::size_t>& chosen);
    std::size_t left(std::size_t budget) const noexcept;

    std::vector<FileGroup> files_;
    std::vector<render::SourceFile> sources_; // of files_
    bool focused_ = false;
    bool neighbours_ = false;
    Pool named_;
    Pool beside_;
    Pool walked_;
    std::size_t wanted_ = 0;
    std::size_t filled_ = 0;
    std::vector<std::vector<std::size_t>> shown_; // of files_
    std::set<std::size_t> shown_rank_;
};

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_EXPLORE_SOURCE_HPP
