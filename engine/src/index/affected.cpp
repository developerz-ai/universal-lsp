#include "engine/index/affected.hpp"

#include "analysis/index/beside_code.hpp"
#include "index/affected_walk.hpp"
#include "index/given_tests.hpp"
#include "index/named_programs.hpp"
#include "index/program_starts.hpp"
#include "index/sure_tests.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <map>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::NodeKind;
using analysis::index::SymbolTable;

/// The tests to run, from what the walk reaches; and what keeps them from being all there are.
class AffectedList {
public:
    AffectedList(const IndexSnapshot& snap, const std::filesystem::path& root,
                 const AffectedAsk& ask)
        : snap_(snap), g_(snap.graph()), t_(snap.symbols()), ask_(ask), root_(root), starts_(snap),
          tests_(snap), given_(snap, tests_), named_(snap, root, tests_),
          walk_(snap, root, tests_, starts_, ask), handed_(snap.files().size(), false) {}

    AffectedTests run(std::span<const std::uint32_t> changed) {
        for (const auto node : changed) {
            if (node != kNoIndex) {
                walk_.start(node);
                const NodeRef ref = g_.ref(node);
                changed_.insert(ref.file);
                if (ref.row == kNoIndex) {
                    hand(ref.file); // the code of a conftest.py that is in no fixture
                }
            }
        }
        for (const GoneDefinition& each : ask_.gone.definitions) {
            walk_.start(each);
        }
        AffectedTests out;
        out.all = unbounded();
        walk(out);
        out.deeper = walk_.deeper();
        out.too_large = too_large(out.all);
        auto every = tests_.all();
        out.known = every.size();
        if (out.all) {
            out.files = std::move(every);
        } else {
            if (ask_.outside && !out.doubts.empty()) {
                for (const auto file : *ask_.outside) {
                    handed_[file] = true;
                }
            }
            out.files = list();
        }
        out.unlisted = tests_.others([&](std::uint32_t file) {
            return (out.all || walk_.touched(file)) && starts_.at_file(file) &&
                   given(file).empty(); // a framework loads it for the tests
        });
        account_over_limit(out);
        return out;
    }

private:
    void account_over_limit(AffectedTests& out) const {
        auto candidates = tests_.over_limit(root_, ask_.expired, ask_.stop);
        if (candidates.empty()) {
            return;
        }
        std::vector<std::string_view> gone;
        for (const auto& each : ask_.gone.definitions) {
            gone.push_back(last_name(each.name));
        }
        const auto names = both_of(names_to_look_for(snap_, walk_.reached()), gone);
        const auto all = both_of(names, files_to_look_for(snap_, walk_.reached()));
        TestFiles::search(root_, all, candidates, ask_.expired, ask_.stop);
        // Of every test the walk stopped before it had all names, and one that starts the program
        // writes none. So it did where each that the index knows was on the list.
        const bool every_name = !out.all && !all.empty() && snap_.status().too_large != nullptr;
        for (const auto& file : candidates) {
            if (file.excluded) {
                std::erase(out.too_large, file.path);
                continue;
            }
            if (file.non_test) {
                if (file.mentions(names) &&
                    std::ranges::find(out.too_large, file.path) == out.too_large.end()) {
                    out.too_large.emplace_back(file.path);
                }
                continue;
            }
            const bool changed = std::ranges::find(ask_.changed_unindexed, file.path) !=
                                 ask_.changed_unindexed.end();
            // The walk found a name there, one that the definition has no more than goes by.
            const bool told = file.searched && walk_.too_large().contains(std::string(file.path));
            const bool writes = file.mentions(all) || told;
            if (file.runnable) {
                std::erase(out.too_large, file.path);
            }
            if (file.runnable && ((changed && !file.prefix.empty()) || writes)) {
                out.files.emplace_back(file.path);
            } else if (writes || !every_name || !file.searched) {
                out.over_limit.emplace_back(file.path);
            }
        }
        std::ranges::sort(out.files);
        out.files.erase(std::unique(out.files.begin(), out.files.end()), out.files.end());
    }

    void walk(AffectedTests& out) {
        for (std::size_t from = 0;;) {
            walk_.follow();
            hand_out(from);
            out.files = list();
            // No indexed test can be missing from that. One of a file that is too large to be
            // indexed can: it may write a name, or start the program and write none.
            if (!out.all && snap_.status().too_large == nullptr && every_test_is_listed()) {
                out.doubts.clear();
                return;
            }
            // Whatever is found from here on, somebody starts it: every test file it is. The names
            // are not looked for then, which reads the whole repository for reasons more.
            out.doubts = among_reached(from, [&](std::uint32_t node) { return starts(node); });
            out.all = out.all || !bounded(out.doubts);
            if (out.all) {
                return;
            }
            from = walk_.reached().size();
            const bool more = walk_.waiting() || walk_.read_names();
            const bool late = !walk_.unread().empty() && ask_.expired && ask_.expired();
            if (more && !late) {
                continue;
            }
            out.doubts = doubts();
            out.all = !bounded(out.doubts);
            if (out.all || !walk_.waiting()) {
                return;
            }
        }
    }

    /// Whether what changed is not all known, so that nothing bounds the list.
    bool unbounded() const { return ask_.unknown || !ask_.gone.whole(); }

    /// AffectedTests::too_large. Of `every` test the walk stopped before it had asked for all
    /// names, and a test may start the program and write none of them: its path says that it is
    /// one.
    std::vector<std::string> too_large(bool every) const {
        std::set<std::string> out = walk_.too_large();
        if (const auto& large = snap_.status().too_large; every && large != nullptr) {
            for (const UnreadFile& file : *large) {
                if (analysis::index::test_path(file.path)) {
                    out.insert(file.path);
                }
            }
        }
        return {out.begin(), out.end()};
    }

    bool bounded(const std::vector<Doubt>& doubts) const {
        return doubts.empty() ||
               (ask_.outside && std::ranges::all_of(doubts, &Doubt::from_outside));
    }

    /// Whether `row` is a test, or has one in it: a runner starts it, and its file is listed.
    bool is_a_test(Row row) const {
        return tests_.any(snap_.row_file(row), [&](std::uint32_t test) {
            return test != kNoIndex && walk_.inside(test, snap_.row_node(row));
        });
    }

    std::vector<std::string> list() {
        listed_.assign(snap_.files().size(), false);
        std::vector<std::string> out;
        for (std::uint32_t file = 0; file < listed_.size(); ++file) { // in the order of paths
            listed_[file] = handed_[file] ||
                            (walk_.touched(file) && tests_.reached(file, [&](std::uint32_t test) {
                                return walk_.saw(test);
                            }));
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
        const Row owner = walk_.owner_of(ref.row);
        const bool type = analysis::graph::names_type(kind);
        if (walk_.handed_out(node) && !loaded_in_program(ref.file)) {
            return !is_a_test(ref.row);
        }
        if (walk_.used(node) || starts_.loaded(ref.file) || kind == NodeKind::module ||
            (owner != SymbolTable::kNoRow && t_.kind[owner] != NodeKind::module) ||
            (type && walk_.used_by_name(ref.row))) {
            return false; // who uses it, loads it or holds it was reached
        }
        // A plain function that nothing names is one that nothing calls.
        return (type || holds_value(kind) || starts_.found_by_place(ref.row) ||
                starts_.decorated(ref.row)) &&
               !is_a_test(ref.row);
    }

    /// Whether another file imports it that is none of the tests.
    bool loaded_in_program(std::uint32_t file) const {
        return std::ranges::any_of(g_.in(snap_.file_node(file)), [&](const QueryEdge& e) {
            const auto by = g_.ref(e.node).file;
            return e.kind == analysis::graph::EdgeKind::imports && by != file && !tests_.either(by);
        });
    }

    /// Doubt::from_outside. Every test runs with what a tool reads by its name (`Rakefile`,
    /// `build.rs`), or loads (`vite.config.ts`), and with a constant in a file of settings.
    bool from_outside(const NodeRef& ref) {
        if (tests_.built_with(ref.file)) {
            return false;
        }
        return ref.row == kNoIndex ? starts_.is_program(ref.file) || named_.has(ref.file)
                                   : starts_.at(ref.row) || !holds_value(t_.kind[ref.row]);
    }

    /// What a framework calls by its name, or finds by a mark on it (`@hookimpl`), goes to the
    /// tests it is given to, whoever else uses it. A fixture or a factory is asked for by its name,
    /// and goes to who does: to all of them where nobody here is seen to.
    void hand_out(std::size_t from) {
        for (const auto node : walk_.reached() | std::views::drop(from)) {
            const NodeRef ref = g_.ref(node);
            if (ref.row == kNoIndex) {
                continue;
            }
            for (const auto test : given_.of_function(ref.row)) {
                handed_[test] = true;
            }
            if (!given(ref.file).empty() &&
                (tests_.provides(ref.row) ? !walk_.used(node) : starts_.decorated(ref.row))) {
                hand(ref.file);
            }
        }
    }

    /// Of a file, once: GivenTests::of_file.
    const std::vector<std::uint32_t>& given(std::uint32_t file) {
        const auto [at, fresh] = given_to_.try_emplace(file);
        if (fresh) {
            at->second = given_.of_file(file);
        }
        return at->second;
    }

    /// Whether the tests that get `file` are known. They are on the list then.
    bool hand(std::uint32_t file) {
        for (const auto test : given(file)) {
            handed_[test] = true;
        }
        return !given(file).empty();
    }

    /// A doubt for each node reached, from the `from`th on, that `doubted` holds for, but for those
    /// that lead on to known tests. A file by itself is one more only where no definition in it is.
    std::vector<Doubt> among_reached(std::size_t from,
                                     const std::function<bool(std::uint32_t)>& doubted) {
        std::vector<Doubt> out;
        std::vector<Doubt> by_name;
        std::set<std::uint32_t> files;
        for (const bool file_nodes : {false, true}) {
            for (const auto node : walk_.reached() | std::views::drop(from)) {
                const NodeRef ref = g_.ref(node);
                const bool beside_tests = tests_.by_path(ref.file);
                if ((ref.row == kNoIndex) != file_nodes ||
                    (file_nodes && files.contains(ref.file)) ||
                    (beside_tests && tests_.is_test(ref.file)) || // a runner starts what is in it
                    !doubted(node) || hand(ref.file)) {
                    continue;
                }
                files.insert(ref.file);
                const Doubt doubt{.node = node,
                                  .kind = beside_tests ? DoubtKind::test_support
                                                       : DoubtKind::entry_point,
                                  .guessed = walk_.guessed(node),
                                  .from_outside = !beside_tests && from_outside(ref)};
                (started_by_name(node, beside_tests) ? by_name : out).push_back(doubt);
            }
        }
        // Whoever starts one is looked for in all the text there is, and beside a doubt that
        // nothing bounds it changes no list.
        if (unbounded() || !bounded(out)) {
            out.insert(out.end(), by_name.begin(), by_name.end());
        } else {
            follow_names(by_name, out);
        }
        sort(out);
        return out;
    }

    /// Whether nothing starts `node`, a doubt, but who writes the name of its file. A program
    /// beside the tests is there for them alone: what a framework loads by its place, its plugin
    /// says (`tests.given`).
    bool started_by_name(std::uint32_t node, bool beside_tests) {
        const NodeRef ref = g_.ref(node);
        if (ref.row != kNoIndex && t_.kind[ref.row] == NodeKind::route) {
            return false; // by its path, whatever the file is called
        }
        return named_.has(ref.file) || (beside_tests && tests_.declares(ref.file) && starts(node));
    }

    /// Goes on from each of `programs` to where the code writes its name. Those that somebody may
    /// start from elsewhere stay `doubts`.
    void follow_names(const std::vector<Doubt>& programs, std::vector<Doubt>& doubts) {
        std::vector<std::uint32_t> files;
        for (const Doubt& each : programs) {
            const auto file = g_.ref(each.node).file;
            if (!named_from_.contains(file) && std::ranges::find(files, file) == files.end()) {
                files.push_back(file);
            }
        }
        auto found = named_.starts_of(files, ask_.expired);
        for (std::size_t i = 0; i < files.size(); ++i) {
            named_from_.emplace(files[i], std::move(found[i]));
        }
        for (const Doubt& each : programs) {
            const auto& starts = named_from_.at(g_.ref(each.node).file);
            if (starts.unread) { // no matter of who starts the program: nothing bounds it
                doubts.push_back({.node = each.node, .kind = DoubtKind::unread_uses});
                continue;
            }
            if (starts.open) {
                doubts.push_back(each);
                continue;
            }
            for (const auto& place : starts.places) {
                walk_.used_at(each.node, place.file, place.begin);
            }
        }
    }

    void sort(std::vector<Doubt>& doubts) const {
        std::ranges::sort(doubts, {}, [&](const Doubt& doubt) {
            const NodeRef& ref = g_.ref(doubt.node);
            return std::tuple(ref.file, ref.row == kNoIndex ? 0U : t_.start_line[ref.row] + 1,
                              doubt.kind, doubt.node);
        });
    }

    /// Everything that keeps the list from being whole, once the walk is at its end.
    std::vector<Doubt> doubts() {
        auto out = among_reached(0, [&](std::uint32_t node) { return started_outside(node); });
        std::set<std::uint32_t> doubted;
        for (const Doubt& doubt : out) {
            doubted.insert(g_.ref(doubt.node).file);
        }
        for (const auto file : changed_) {
            if (doubted.contains(file) || walk_.left(file) || tests_.has(file) ||
                (tests_.by_path(file) && tests_.is_test(file)) || named_from_.contains(file) ||
                analysis::index::is_document(snap_.files()[file]->language()) || hand(file)) {
                continue;
            }
            const auto leaves = walk_.leaves(file);
            if (leaves.value_or(false)) {
                continue;
            }
            out.push_back({.node = snap_.file_node(file),
                           .kind = !leaves                ? DoubtKind::unread_uses
                                   : tests_.by_path(file) ? DoubtKind::test_support
                                                          : DoubtKind::unused_file});
        }
        out.insert(out.end(), walk_.unread().begin(), walk_.unread().end());
        sort(out);
        return out;
    }

    const IndexSnapshot& snap_;
    const QueryGraph& g_;
    const SymbolTable& t_;
    const AffectedAsk& ask_;
    const std::filesystem::path& root_;
    ProgramStarts starts_;
    TestFiles tests_;
    GivenTests given_;
    NamedPrograms named_;
    AffectedWalk walk_;
    std::set<std::uint32_t> changed_; // files
    std::vector<bool> listed_;        // by file
    std::vector<bool> handed_;        // by file: a test that is given something reached
    std::map<std::uint32_t, std::vector<std::uint32_t>> given_to_; // by file asked of
    std::map<std::uint32_t, NamedPrograms::Starts> named_from_;    // by file of a program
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
    auto out = AffectedList(snap, root, ask).run(changed);
    auto hops = proven_hops(snap, changed, ask.depth);
    prove(snap, hops.away, out.doubts);
    out.sure = sure_tests(snap, hops.away);
    out.holders = std::move(hops.holders);
    // What the walk stopped before it reached is proven all the same.
    std::set<std::string_view> sure(out.sure.begin(), out.sure.end());
    std::vector<std::string> files = out.sure;
    std::ranges::copy_if(out.files, std::back_inserter(files),
                         [&](const std::string& path) { return !sure.contains(path); });
    out.files = std::move(files);
    return out;
}

} // namespace ulsp::indexer
