// Everything a change can reach (engine/index/affected.hpp): along the edges, certain and guessed,
// and to where the code spells a name that no edge explains. It says what was reached, and how;
// what that means for the tests to run is index/affected.cpp's.
#ifndef ULSP_ENGINE_SRC_INDEX_AFFECTED_WALK_HPP
#define ULSP_ENGINE_SRC_INDEX_AFFECTED_WALK_HPP

#include "engine/index/affected.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "index/innermost_rows.hpp"
#include "index/made_by_name.hpp"
#include "index/program_starts.hpp"
#include "index/same_name.hpp"
#include "index/shapes.hpp"
#include "index/test_files.hpp"

#include <cstddef>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// Whether what is of `kind` is read, and not called.
inline bool holds_value(analysis::graph::NodeKind kind) {
    const auto def = analysis::graph::def_kind(kind);
    return def && analysis::extract::holds_value(*def);
}

class AffectedWalk {
public:
    using Row = analysis::index::Row;

    /// `snap`, `tests`, `starts` and `ask` have to outlive it. Once AffectedAsk::expired, no more
    /// names are read, and that is `unread`.
    AffectedWalk(const IndexSnapshot& snap, const std::filesystem::path& root,
                 const TestFiles& tests, ProgramStarts& starts, const AffectedAsk& ask);

    /// `node` was changed, and what overrides it has to change along.
    void start(std::uint32_t node);

    /// The change takes `gone` away: who writes its name is one hop from that.
    void start(const GoneDefinition& gone);

    /// The edges of everything reached, to their end.
    void follow();

    /// The places that spell the name of what was reached since the last time, where no edge
    /// says what they mean, and those that use it and do not write it (index/implied_uses.hpp).
    /// Whether they lead on.
    ///
    /// A test's own is asked of tests alone, as a factory is that makes something for them, and its
    /// members of nobody: `x.calls` is the `calls` of a class in a test where somebody has one, who
    /// wrote the name of that class.
    bool read_names();

    /// The code at `begin` of `file` runs `node`, which was reached.
    void used_at(std::uint32_t node, std::uint32_t file, std::uint32_t begin);

    /// Whether follow() has more to do.
    bool waiting() const noexcept { return !queue_.empty(); }

    /// Dense nodes, in the order they were reached.
    const std::vector<std::uint32_t>& reached() const noexcept { return reached_; }

    bool saw(std::uint32_t node) const { return seen_[node] != kNoIndex; }

    /// Doubt::guessed of a node reached.
    std::uint32_t guessed(std::uint32_t node) const { return guessed_[node]; }

    /// Whether something but itself uses it, of a node reached.
    bool used(std::uint32_t node) const { return used_[node]; }

    /// Whether a decorator gives `node`, a function or a type, to somebody, and nobody but tests is
    /// seen to use it: the test that calls a task does not say who else starts it.
    bool handed_out(std::uint32_t node);

    /// The same of a type or a module wherever it is opened again.
    bool used_by_name(Row type);

    /// Whether something in the file was reached.
    bool touched(std::uint32_t file) const { return touched_[file]; }

    /// Whether something of another file uses the file.
    bool left(std::uint32_t file) const { return left_[file]; }

    /// Whether a place outside the changed `file`, reached or not, may use a member of it. nullopt:
    /// none was found, and not every place was looked at.
    std::optional<bool> leaves(std::uint32_t file) const;

    /// Whether more depends on the change, past the depth asked for.
    bool deeper() const noexcept { return deeper_; }

    /// The names whose places were not all read (DoubtKind::unread_uses): one of a file says it.
    const std::vector<Doubt>& unread() const noexcept { return unread_names_; }

    /// The files of no index that write the name of something reached (AffectedTests::too_large).
    const std::set<std::string>& too_large() const noexcept { return too_large_; }

    /// Whether `node` is `around`, or in it.
    bool inside(std::uint32_t node, std::uint32_t around) const;

    /// What `row` is declared in, or the type it is a member of from outside.
    Row owner_of(Row row) const;

private:
    void reach(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed = kNoIndex);
    void hold(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed);
    void mark(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed);
    void used_by(std::uint32_t node, std::uint32_t user, std::uint32_t depth, bool proven = false);
    void held_by(std::uint32_t node, std::uint32_t depth, bool proven);
    void used_by_shape(std::uint32_t node);
    void not_all_read(std::uint32_t node);
    void look(const std::vector<std::uint32_t>& asked,
              const std::function<bool(std::uint32_t, std::uint32_t)>& settled);
    void used_at(std::uint32_t node, const std::vector<NameUse>& places);
    void run_by_jsx(std::uint32_t node);
    std::uint32_t around(std::uint32_t file, std::uint32_t begin);
    bool is_member(Row row) const;
    bool had_by_name(std::uint32_t node);
    bool by_its_path(std::uint32_t node, const NameUse& use) const;
    bool of_a_test(std::uint32_t node) const;

    const IndexSnapshot& snap_;
    const QueryGraph& g_;
    const analysis::index::SymbolTable& t_;
    const TestFiles& tests_;
    ProgramStarts& starts_;
    const AffectedAsk& ask_;
    UsesWalk uses_;
    SameNames names_;
    MadeByName made_;
    NameScan disk_;
    ScanTime time_{disk_};
    Shapes shapes_;
    /// owner_of(), which looks for the type by its name and is asked of a node at each step.
    mutable analysis::FlatMap<Row, Row> owners_;
    std::vector<std::uint32_t> seen_;    // by node: how far from the change
    std::vector<bool> followed_;         // by node: follow() had it, or a twin of it
    std::vector<std::uint32_t> guessed_; // by node reached: Doubt::guessed
    std::vector<bool> used_;             // by node reached: something but itself uses it
    std::vector<bool> proven_;           // of those, by a certain edge
    std::vector<bool> in_program_;       // of those, by something that is in no file of tests
    std::vector<bool> touched_;          // by file: something of it was reached
    std::vector<bool> left_;             // by file: something of another file uses it
    std::vector<bool> paired_;           // by file: its `tests` edges were followed
    std::mutex rows_mutex_;              // around() is asked from each thread of a scan
    std::map<std::uint32_t, InnermostRows> rows_in_; // by file asked of
    std::optional<std::vector<std::uint32_t>> jsx_;  // files with an element, once asked for
    std::deque<std::uint32_t> queue_;
    std::vector<std::uint32_t> reached_;
    std::size_t read_ = 0;           // of those, whose name was looked for
    std::set<std::uint32_t> unread_; // the files with a name whose places were not all read
    std::vector<Doubt> unread_names_;
    std::set<std::string> too_large_;
    bool deeper_ = false;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_AFFECTED_WALK_HPP
