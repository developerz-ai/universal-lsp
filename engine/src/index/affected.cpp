#include "engine/index/affected.hpp"

#include "analysis/index/beside_code.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "index/innermost_rows.hpp"
#include "index/name_subject.hpp"
#include "index/program_starts.hpp"
#include "index/same_name.hpp"
#include "index/sure_tests.hpp"
#include "index/test_files.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::SymbolTable;

/// Places of one name that are followed. A name with more is a doubt.
constexpr std::size_t most_uses = 200;

bool holds_value(NodeKind kind) {
    const auto def = analysis::graph::def_kind(kind);
    return def && analysis::extract::holds_value(*def);
}

class AffectedWalk {
public:
    AffectedWalk(const IndexSnapshot& snap, const std::filesystem::path& root,
                 const AffectedAsk& ask)
        : snap_(snap), g_(snap.graph()), t_(snap.symbols()), root_(root), ask_(ask), uses_(snap),
          starts_(snap), tests_(snap), seen_(g_.size(), kNoIndex), guessed_(g_.size(), kNoIndex),
          used_(g_.size(), false), proven_(g_.size(), false), touched_(snap.files().size(), false),
          left_(snap.files().size(), false), paired_(snap.files().size(), false) {}

    AffectedTests run(std::span<const std::uint32_t> changed) {
        AffectedTests out;
        out.all = ask_.unknown;
        walk(changed, out);
        if (out.all) {
            out.files = tests_.all();
        }
        return out;
    }

private:
    void walk(std::span<const std::uint32_t> changed, AffectedTests& out) {
        for (const auto node : changed) {
            if (node != kNoIndex) {
                reach(node, 0);
                for (const QueryEdge& e : overriders_of(snap_, node)) {
                    reach(e.node, 0); // it has to change along
                }
            }
        }
        bool whole = false;
        do {
            const auto from = reached_.size();
            follow();
            out.files = list();
            whole = every_test_is_listed();
            if (whole && !out.all) {
                return; // nothing can be missing from that
            }
            // Whatever is found from here on, somebody starts it: every test file it is. The names
            // are not looked for then, which reads the whole repository for reasons more.
            out.doubts = among_reached(from, [&](std::uint32_t node) { return starts(node); });
            out.all = out.all || !out.doubts.empty();
            if (out.all) {
                out.deeper = deeper_;
                return;
            }
        } while (!whole && read_names());
        out.deeper = deeper_;
        out.doubts = doubts(changed);
        out.all = out.all || !out.doubts.empty();
    }

    /// `node` runs, or may, what was changed.
    void reach(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed = kNoIndex) {
        if (seen_[node] == kNoIndex) {
            mark(node, depth, guessed);
            queue_.push_back(node);
        }
    }

    /// The same for what is no hop away: who holds `node` is as near as it is.
    void hold(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed) {
        if (node != kNoIndex && seen_[node] == kNoIndex) {
            mark(node, depth, guessed);
            queue_.push_front(node);
        }
    }

    void mark(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed) {
        for (const auto twin : g_.entity(node)) { // a C/C++ function's are one
            seen_[twin] = depth;
            guessed_[twin] = guessed;
            touched_[g_.ref(twin).file] = true;
        }
    }

    /// From `node`, which is `depth` hops away, to one that uses it, `proven` or by its name.
    void used_by(std::uint32_t node, std::uint32_t user, std::uint32_t depth, bool proven = false) {
        if (inside(user, node)) {
            return; // recursion, and a job that starts itself again
        }
        if (!proven && of_a_test(node) &&
            (is_member(g_.ref(node).row) || !tests_.either(g_.ref(user).file))) {
            return; // read_names() says why
        }
        used_[node] = true;
        if (g_.ref(user).file != g_.ref(node).file) {
            left_[g_.ref(node).file] = true;
        }
        if (seen_[user] != kNoIndex) {
            return;
        }
        if (depth >= ask_.depth) {
            deeper_ = true;
            return;
        }
        reach(user, depth + 1, proven || guessed_[node] != kNoIndex ? guessed_[node] : node);
    }

    bool inside(std::uint32_t node, std::uint32_t around) const {
        if (node == around) {
            return true;
        }
        const Row outer = g_.ref(around).row;
        for (Row row = g_.ref(node).row; row != kNoIndex; row = t_.parent[row]) {
            if (row == outer) {
                return outer != kNoIndex;
            }
        }
        return false;
    }

    /// The edges of everything reached, to their end.
    void follow() {
        while (!queue_.empty()) {
            const auto node = queue_.front();
            queue_.pop_front();
            reached_.push_back(node);
            for (const QueryEdge& e : uses_.uses_of(node)) {
                if (is_dependency(e.kind)) {
                    proven_[node] = proven_[node] || (certain(e) && !inside(e.node, node));
                    used_by(node, e.node, seen_[node], certain(e));
                }
            }
            for (const auto twin : g_.entity(node)) {
                held_by(twin, seen_[node], proven_[node]);
            }
            for (const auto other : names_.maybe_twins(node)) { // what uses it says so
                used_[node] = left_[g_.ref(node).file] = true;
                proven_[node] = true;
                hold(other, seen_[node], guessed_[node]);
            }
        }
    }

    /// Who can run `node` without writing its name.
    void held_by(std::uint32_t node, std::uint32_t depth, bool proven) {
        const NodeRef ref = g_.ref(node);
        const auto file = snap_.file_node(ref.file);
        if (!paired_[ref.file]) {
            paired_[ref.file] = true;
            for (const QueryEdge& e : g_.in(file)) { // the test file called after it
                if (e.kind == EdgeKind::tests) {
                    used_by(file, e.node, depth);
                }
            }
        }
        if (ref.row == kNoIndex) {
            return;
        }
        const Row owner = owner_of(ref.row);
        if (!is_member(ref.row)) {
            if (!proven) { // of a function in a function, that one runs it
                const bool in_scope =
                    owner != SymbolTable::kNoRow && t_.kind[owner] != NodeKind::module;
                hold(in_scope ? snap_.row_node(owner) : file, depth, guessed_[node]);
            }
            return;
        }
        for (const auto part : names_.of(owner)) {
            if (part != snap_.row_node(owner) && seen_[part] == kNoIndex) {
                hold(part, depth, guessed_[node]);
                proven_[part] = true; // who loads that file has nothing to do with `node`
            }
        }
        hold(snap_.row_node(owner), depth, guessed_[node]);
    }

    bool is_member(Row row) const {
        if (row == kNoIndex) {
            return false;
        }
        const Row owner = owner_of(row);
        return owner != SymbolTable::kNoRow &&
               (analysis::graph::names_type(t_.kind[owner]) || t_.kind[row] == NodeKind::method);
    }

    /// What `row` is declared in, or the type it is a member of from outside.
    Row owner_of(Row row) const {
        const Row type = member_of(snap_, row);
        return type != SymbolTable::kNoRow ? type : t_.parent[row];
    }

    /// The places that spell the name of what was reached since the last time, where no edge
    /// says what they mean. Whether they lead on.
    ///
    /// A test's own is asked of tests alone, and its members of nobody: `x.calls` is the `calls`
    /// of a class in a test where somebody has one, who wrote the name of that class (held_by()).
    bool read_names() {
        std::vector<std::uint32_t> members;
        std::vector<std::uint32_t> others;
        std::vector<std::uint32_t> of_tests;
        for (; read_ < reached_.size(); ++read_) {
            const auto node = reached_[read_];
            const Row row = g_.ref(node).row;
            if (row == kNoIndex) {
                continue;
            }
            if (!of_a_test(node)) {
                (is_member(row) ? members : others).push_back(node);
            } else if (!is_member(row)) {
                of_tests.push_back(node);
            }
        }
        look(others, [](std::uint32_t, std::uint32_t) { return false; });
        look(of_tests, [&](std::uint32_t file, std::uint32_t) { return !tests_.either(file); });
        // Hundreds of classes have a `setup`: of a member all that counts is where its name
        // leads, and a place in what was reached leads nowhere new.
        look(members, [&](std::uint32_t file, std::uint32_t begin) {
            const auto node = around(file, begin);
            return node != kNoIndex && seen_[node] != kNoIndex;
        });
        return !queue_.empty();
    }

    void look(const std::vector<std::uint32_t>& asked,
              const std::function<bool(std::uint32_t, std::uint32_t)>& settled) {
        // To the end, however long it takes: no deadline.
        const NameScan scan{
            .root = root_, .limit = most_uses, .indexed_words = true, .settled = settled};
        const auto uses = unexplained_uses(snap_, asked, scan);
        for (std::size_t i = 0; i < asked.size(); ++i) {
            const auto file = g_.ref(asked[i]).file;
            if (uses[i].more || !uses[i].complete) {
                if (unread_.insert(file).second) {
                    unread_names_.push_back({asked[i], DoubtKind::unread_uses}); // one says it
                }
                hold(snap_.file_node(file), seen_[asked[i]], guessed_[asked[i]]);
            }
            for (const auto* places :
                 {&uses[i].unexplained, &uses[i].along, &uses[i].taken, &uses[i].aliases}) {
                used_at(asked[i], *places);
            }
            // `MIDDLEWARE = ["app.Guard"]`: what nothing proven calls is called by it.
            if (!proven_[asked[i]] && !holds_value(t_.kind[g_.ref(asked[i]).row])) {
                used_at(asked[i], uses[i].quoted);
            }
        }
    }

    void used_at(std::uint32_t node, const std::vector<NameUse>& places) {
        for (const auto& use : places) {
            if (const auto user = around(use.file, use.begin); user != kNoIndex) {
                used_by(node, user, seen_[node]);
            }
        }
    }

    /// What the code at `begin` is in.
    std::uint32_t around(std::uint32_t file, std::uint32_t begin) {
        const auto row = rows_in_.try_emplace(file, snap_, file).first->second.at(begin);
        return row ? snap_.row_node(*row) : snap_.file_node(file);
    }

    /// Whether a place outside a changed file, reached or not, may use a member of it.
    bool leaves(std::uint32_t file) {
        std::vector<std::uint32_t> members;
        for (const auto node : reached_) {
            const NodeRef& ref = g_.ref(node);
            if (ref.file == file && ref.row != kNoIndex && is_member(ref.row)) {
                members.push_back(node);
            }
        }
        const auto uses = unexplained_uses(
            snap_, members, {.root = root_, .limit = most_uses, .indexed_words = true});
        return std::ranges::any_of(uses, [&](const NameUses& each) {
            return std::ranges::any_of(each.unexplained,
                                       [&](const NameUse& use) { return use.file != file; });
        });
    }

    bool of_a_test(std::uint32_t node) const {
        const auto file = g_.ref(node).file;
        return tests_.by_path(file) && tests_.has(file);
    }

    /// Whether `row` is a test, or has one in it: a runner starts it, and its file is listed.
    bool is_a_test(Row row) const {
        return tests_.any(snap_.row_file(row), [&](std::uint32_t test) {
            return test != kNoIndex && inside(test, snap_.row_node(row));
        });
    }

    std::vector<std::string> list() {
        listed_.assign(touched_.size(), false);
        std::vector<std::string> out;
        for (std::uint32_t file = 0; file < touched_.size(); ++file) { // in the order of paths
            listed_[file] = touched_[file] && tests_.reached(file, [&](std::uint32_t test) {
                return seen_[test] != kNoIndex;
            });
            if (listed_[file]) {
                out.push_back(snap_.files()[file]->path);
            }
        }
        return out;
    }

    /// False where there is none: that nothing is listed proves nothing then.
    bool every_test_is_listed() const {
        bool any = false;
        for (std::uint32_t file = 0; file < listed_.size(); ++file) {
            if (tests_.runs(file)) {
                if (!listed_[file]) {
                    return false;
                }
                any = true;
            }
        }
        return any;
    }

    /// Whether `node` is started from outside the code, whatever else is reached.
    bool starts(std::uint32_t node) {
        const NodeRef ref = g_.ref(node);
        return ref.row == kNoIndex ? starts_.at_file(ref.file) : starts_.at(ref.row);
    }

    /// Whether what starts `node`, which was reached, may be nothing here.
    bool started_outside(std::uint32_t node) {
        if (starts(node)) {
            return true; // a test may run the program, whoever else calls its `main`
        }
        const NodeRef ref = g_.ref(node);
        if (ref.row == kNoIndex || analysis::index::beside_code(t_, ref.row)) {
            return false;
        }
        const NodeKind kind = t_.kind[ref.row];
        const Row owner = owner_of(ref.row);
        const bool type = analysis::graph::names_type(kind);
        if (used_[node] || starts_.loaded(ref.file) || kind == NodeKind::module ||
            (owner != SymbolTable::kNoRow && t_.kind[owner] != NodeKind::module) ||
            (type && std::ranges::any_of(names_.of(ref.row),
                                         [&](std::uint32_t part) { return used_[part]; }))) {
            return false; // who uses it, loads it or holds it was reached
        }
        // A plain function that nothing names is one that nothing calls.
        return (type || holds_value(kind) || starts_.found_by_place(ref.row) ||
                starts_.decorated(ref.row)) &&
               !is_a_test(ref.row);
    }

    /// A doubt for each node reached, from the `from`th on, that `doubted` holds for. A file by
    /// itself is one more only where no definition in it is.
    std::vector<Doubt> among_reached(std::size_t from,
                                     const std::function<bool(std::uint32_t)>& doubted) const {
        std::vector<Doubt> out;
        std::set<std::uint32_t> files;
        for (const bool file_nodes : {false, true}) {
            for (const auto node : reached_ | std::views::drop(from)) {
                const NodeRef ref = g_.ref(node);
                const bool beside_tests = tests_.by_path(ref.file);
                if ((ref.row == kNoIndex) != file_nodes ||
                    (file_nodes && files.contains(ref.file)) ||
                    (beside_tests && tests_.has(ref.file)) || // a runner starts what is in it
                    !doubted(node)) {
                    continue;
                }
                files.insert(ref.file);
                out.push_back(
                    {.node = node,
                     .kind = beside_tests ? DoubtKind::test_support : DoubtKind::entry_point,
                     .guessed = guessed_[node]});
            }
        }
        sort(out);
        return out;
    }

    void sort(std::vector<Doubt>& doubts) const {
        std::ranges::sort(doubts, {}, [&](const Doubt& doubt) {
            const NodeRef& ref = g_.ref(doubt.node);
            return std::tuple(ref.file, ref.row == kNoIndex ? 0U : t_.start_line[ref.row] + 1,
                              doubt.kind, doubt.node);
        });
    }

    /// Everything that keeps the list from being whole, once the walk is at its end.
    std::vector<Doubt> doubts(std::span<const std::uint32_t> changed) {
        auto out = among_reached(0, [&](std::uint32_t node) { return started_outside(node); });
        std::set<std::uint32_t> doubted;
        for (const Doubt& doubt : out) {
            doubted.insert(g_.ref(doubt.node).file);
        }
        for (const auto node : changed) {
            const auto file = node == kNoIndex ? kNoIndex : g_.ref(node).file;
            if (file == kNoIndex || doubted.contains(file) || left_[file] || tests_.has(file) ||
                analysis::index::is_document(snap_.files()[file]->language()) || leaves(file)) {
                continue;
            }
            doubted.insert(file);
            out.push_back({snap_.file_node(file), tests_.by_path(file) ? DoubtKind::test_support
                                                                       : DoubtKind::unused_file});
        }
        out.insert(out.end(), unread_names_.begin(), unread_names_.end());
        sort(out);
        return out;
    }

    const IndexSnapshot& snap_;
    const QueryGraph& g_;
    const SymbolTable& t_;
    const std::filesystem::path& root_;
    const AffectedAsk& ask_;
    UsesWalk uses_;
    ProgramStarts starts_;
    TestFiles tests_;
    SameNames names_{snap_};
    std::vector<std::uint32_t> seen_;    // by node: how far from the change
    std::vector<std::uint32_t> guessed_; // by node reached: Doubt::guessed
    std::vector<bool> used_;             // by node reached: something but itself uses it
    std::vector<bool> proven_;           // of those, by a certain edge
    std::vector<bool> touched_;          // by file: something of it was reached
    std::vector<bool> left_;             // by file: something of another file uses it
    std::vector<bool> paired_;           // by file: its `tests` edges were followed
    std::vector<bool> listed_;           // by file
    std::map<std::uint32_t, InnermostRows> rows_in_; // by file asked of
    std::deque<std::uint32_t> queue_;
    std::vector<std::uint32_t> reached_; // in the order they were
    std::size_t read_ = 0;               // of those, whose name was looked for
    std::set<std::uint32_t> unread_;     // the files with a name whose places were not all read
    std::vector<Doubt> unread_names_;
    bool deeper_ = false;
};

} // namespace

std::string_view to_string(DoubtKind kind) noexcept {
    switch (kind) {
    case DoubtKind::entry_point:
        return "entry_point";
    case DoubtKind::test_support:
        return "test_support";
    case DoubtKind::unused_file:
        return "unused_file";
    case DoubtKind::unread_uses:
        return "unread_uses";
    }
    return "";
}

AffectedTests affected_tests(const IndexSnapshot& snap, std::span<const std::uint32_t> changed,
                             const std::filesystem::path& root, const AffectedAsk& ask) {
    AffectedTests out;
    if (ask.unknown && !ask.reasons) {
        out.files = TestFiles(snap).all();
        out.all = true;
        return out;
    }
    out = AffectedWalk(snap, root, ask).run(changed);
    if (!ask.reasons && out.doubts.empty()) {
        return out;
    }
    const auto hops = proven_hops(snap, changed, ask.depth);
    prove(snap, hops, out.doubts);
    if (ask.reasons) {
        out.sure = sure_tests(snap, hops);
    }
    return out;
}

} // namespace ulsp::indexer
