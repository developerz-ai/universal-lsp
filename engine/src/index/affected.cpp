#include "engine/index/affected.hpp"

#include "analysis/index/beside_code.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/trace.hpp"
#include "index/entrypoints.hpp"
#include "index/name_subject.hpp"
#include "index/same_name.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::SymbolTable;

/// Places of one name that are followed. A name with more is a doubt.
constexpr std::size_t most_uses = 200;

bool is_test_path(std::string_view path) {
    return (analysis::index::path_flags(path) & analysis::index::symbol_flags::test) != 0;
}

bool holds_value(NodeKind kind) {
    const auto def = analysis::graph::def_kind(kind);
    return def && analysis::extract::holds_value(*def);
}

/// Whether loading the file runs a call: a script, a file of routes, a factory.
bool calls_at_its_top(const FileFacts& facts) {
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        const auto context = facts.refs.context[i];
        const bool runs = context == RefContext::call || context == RefContext::instantiate;
        const auto at = facts.refs.range[i].bytes.begin;
        if (runs && facts.refs.enclosing[i] == kNone &&
            std::ranges::none_of(facts.imports.range, [&](const auto& import) {
                return import.bytes.begin <= at && at < import.bytes.end; // `require("x")`
            })) {
            return true;
        }
    }
    return false;
}

class AffectedWalk {
public:
    AffectedWalk(const IndexSnapshot& snap, std::uint32_t depth, const std::filesystem::path& root)
        : snap_(snap), g_(snap.graph()), t_(snap.symbols()), root_(root), depth_(depth),
          uses_(snap), entrypoints_(snap.languages()), seen_(g_.size(), kNoIndex),
          used_(g_.size(), false), proven_(g_.size(), false), touched_(snap.files().size(), false),
          left_(snap.files().size(), false), paired_(snap.files().size(), false) {}

    AffectedTests run(std::span<const std::uint32_t> changed) {
        for (const auto node : changed) {
            if (node != kNoIndex) {
                reach(node, 0);
                for (const QueryEdge& e : overriders_of(snap_, node)) {
                    reach(e.node, 0); // it has to change along
                }
            }
        }
        do {
            follow();
        } while (read_names());
        AffectedTests out;
        out.files = list();
        out.deeper = deeper_;
        find_doubts(changed);
        if (!doubts_.empty() && !every_test_is_listed()) {
            out.doubts = std::move(doubts_);
        }
        return out;
    }

private:
    /// `node` runs, or may, what was changed.
    void reach(std::uint32_t node, std::uint32_t depth) {
        if (seen_[node] == kNoIndex) {
            mark(node, depth);
            queue_.push_back(node);
        }
    }

    /// The same for what is no hop away: who holds `node` is as near as it is.
    void hold(std::uint32_t node, std::uint32_t depth) {
        if (node != kNoIndex && seen_[node] == kNoIndex) {
            mark(node, depth);
            queue_.push_front(node);
        }
    }

    void mark(std::uint32_t node, std::uint32_t depth) {
        for (const auto twin : g_.entity(node)) { // a C/C++ function's are one
            seen_[twin] = depth;
            touched_[g_.ref(twin).file] = true;
        }
    }

    /// From `node`, which is `depth` hops away, to one that uses it.
    void used_by(std::uint32_t node, std::uint32_t user, std::uint32_t depth) {
        if (inside(user, node)) {
            return; // recursion, and a job that starts itself again
        }
        used_[node] = true;
        if (g_.ref(user).file != g_.ref(node).file) {
            left_[g_.ref(node).file] = true;
        }
        if (seen_[user] != kNoIndex) {
            return;
        }
        if (depth >= depth_) {
            deeper_ = true;
            return;
        }
        reach(user, depth + 1);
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
                    used_by(node, e.node, seen_[node]);
                }
            }
            for (const auto twin : g_.entity(node)) {
                held_by(twin, seen_[node], proven_[node]);
            }
            for (const auto other : maybe_twins(snap_, node)) { // what uses it says so
                used_[node] = left_[g_.ref(node).file] = true;
                proven_[node] = true;
                hold(other, seen_[node]);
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
        const bool member =
            owner != SymbolTable::kNoRow &&
            (analysis::graph::names_type(t_.kind[owner]) || t_.kind[ref.row] == NodeKind::method);
        if (!member) {
            if (!proven) { // of a function in a function, that one runs it
                const bool in_scope =
                    owner != SymbolTable::kNoRow && t_.kind[owner] != NodeKind::module;
                hold(in_scope ? snap_.row_node(owner) : file, depth);
            }
            return;
        }
        for (const auto part : of_the_name(snap_, owner)) {
            if (part != snap_.row_node(owner) && seen_[part] == kNoIndex) {
                hold(part, depth);
                proven_[part] = true; // who loads that file has nothing to do with `node`
            }
        }
        hold(snap_.row_node(owner), depth);
    }

    /// What `row` is declared in, or the type it is a member of from outside.
    Row owner_of(Row row) const {
        const Row type = member_of(snap_, row);
        return type != SymbolTable::kNoRow ? type : t_.parent[row];
    }

    /// The places that spell the name of what was reached since the last time, where no edge
    /// says what they mean. Whether they lead on.
    bool read_names() {
        std::vector<std::uint32_t> asked;
        for (; read_ < reached_.size(); ++read_) {
            if (g_.ref(reached_[read_]).row != kNoIndex) {
                asked.push_back(reached_[read_]);
            }
        }
        // To the end, however long it takes: no deadline.
        const auto uses = unexplained_uses(
            snap_, asked, {.root = root_, .limit = most_uses, .indexed_words = true});
        for (std::size_t i = 0; i < asked.size(); ++i) {
            const NodeKind kind = t_.kind[g_.ref(asked[i]).row];
            if (uses[i].more || !uses[i].complete) {
                if (unread_.insert(g_.ref(asked[i]).file).second) {
                    doubts_.push_back({asked[i], DoubtKind::unread_uses}); // one says it
                }
                hold(snap_.file_node(g_.ref(asked[i]).file), seen_[asked[i]]);
            }
            for (const auto* places : {&uses[i].unexplained, &uses[i].along, &uses[i].aliases}) {
                used_at(asked[i], *places);
            }
            // `MIDDLEWARE = ["app.Guard"]`: what nothing proven calls is called by it.
            if (!proven_[asked[i]] && !holds_value(kind)) {
                used_at(asked[i], uses[i].quoted);
            }
        }
        return !queue_.empty();
    }

    void used_at(std::uint32_t node, const std::vector<NameUse>& places) {
        for (const auto& use : places) {
            const auto [it, fresh] = around_.try_emplace({use.file, use.begin}, kNoIndex);
            if (fresh) {
                const auto row = enclosing_definition(snap_, use.file, use.line, use.begin);
                it->second = row ? snap_.row_node(*row) : snap_.file_node(use.file);
            }
            if (it->second != kNoIndex) {
                used_by(node, it->second, seen_[node]);
            }
        }
    }

    /// Whether a test of the file, which its path does not call one, was reached.
    bool runs_a_test(std::uint32_t file) const {
        const auto& record = *snap_.files()[file];
        if (record.is_config()) {
            return false;
        }
        const auto& tests = record.extracted->surface().tests;
        return std::ranges::any_of(tests.def, [&](std::uint32_t def) {
            if (def == kNone) {
                return true; // `it("reads", () => ...)`: nothing says which of them it is
            }
            const auto node = snap_.row_node(snap_.rows_of_file(file)[def]);
            return node != kNoIndex && seen_[node] != kNoIndex;
        });
    }

    /// Whether `row` is a test, or has one in it: a runner starts it, and its file is listed.
    bool is_a_test(Row row) const {
        const auto file = snap_.row_file(row);
        const auto& tests = snap_.files()[file]->extracted->surface().tests;
        return std::ranges::any_of(tests.def, [&](std::uint32_t def) {
            const auto node =
                def == kNone ? kNoIndex : snap_.row_node(snap_.rows_of_file(file)[def]);
            return node != kNoIndex && inside(node, snap_.row_node(row));
        });
    }

    bool has_tests(std::uint32_t file) const {
        const auto& record = *snap_.files()[file];
        return !record.is_config() && record.extracted->surface().tests.size() != 0;
    }

    std::vector<std::string> list() {
        listed_.assign(touched_.size(), false);
        std::vector<std::string> out;
        for (std::uint32_t file = 0; file < touched_.size(); ++file) { // in the order of paths
            const auto& path = snap_.files()[file]->path;
            listed_[file] = touched_[file] && (is_test_path(path) || runs_a_test(file));
            if (listed_[file]) {
                out.push_back(path);
            }
        }
        return out;
    }

    bool every_test_is_listed() const {
        for (std::uint32_t file = 0; file < listed_.size(); ++file) {
            const auto& record = *snap_.files()[file];
            if (!listed_[file] && !record.is_config() &&
                (is_test_path(record.path) || has_tests(file))) {
                return false;
            }
        }
        return true;
    }

    bool is_loaded(std::uint32_t file) const {
        const auto in = g_.in(snap_.file_node(file));
        return std::ranges::any_of(in, [&](const QueryEdge& e) {
            return e.kind == EdgeKind::imports && g_.ref(e.node).file != file;
        });
    }

    /// Whether a decorator is on it: `@fixture`, `@shared_task`, `@Component`.
    bool decorated(Row row) const {
        const auto facts = snap_.files()[snap_.row_file(row)]->extracted->full();
        const auto& refs = facts->refs;
        const auto def = snap_.row_def(row);
        for (std::uint32_t i = 0; i < refs.size(); ++i) {
            if (refs.context[i] != RefContext::decorate) {
                continue;
            }
            // In the definition, or, as in Python, before it: the next one there is.
            const auto next = std::ranges::find_if(facts->defs.range, [&](const auto& range) {
                return range.bytes.begin >= refs.range[i].bytes.end;
            });
            if (refs.enclosing[i] == def || next - facts->defs.range.begin() == def) {
                return true;
            }
        }
        return false;
    }

    /// Whether a plugin's `entrypoints.files` has `path`, in a repository of several projects
    /// below the directory of one: `rails/app/controllers/`.
    bool entry_file(std::string_view language, std::string_view path) {
        for (;;) {
            if (entrypoints_.file(language, path)) {
                return true;
            }
            const auto slash = path.find('/');
            if (slash == std::string_view::npos) {
                return false;
            }
            path.remove_prefix(slash + 1);
        }
    }

    /// A route, or the `main` of a program.
    bool starts(Row row) {
        const NodeKind kind = t_.kind[row];
        return kind == NodeKind::route ||
               (analysis::graph::callable(kind) && !analysis::index::beside_code(t_, row) &&
                entrypoints_.function(t_.language(row), t_.name(row)));
    }

    /// Whether what starts `node`, which was reached, may be nothing here.
    bool started_outside(std::uint32_t node) {
        const NodeRef ref = g_.ref(node);
        const auto& record = *snap_.files()[ref.file];
        if (ref.row == kNoIndex) {
            if (record.is_config() || analysis::index::is_document(record.language())) {
                return false; // the code in a README is a sample
            }
            // Loaded with the program too, and what the file runs at its top with it.
            return (std::ranges::any_of(snap_.rows_of_file(ref.file),
                                        [&](Row row) { return starts(row); }) ||
                    (!is_loaded(ref.file) && calls_at_its_top(*record.extracted->full())));
        }
        const NodeKind kind = t_.kind[ref.row];
        if (starts(ref.row)) {
            return true; // a test may run the program, whoever else calls its `main`
        }
        const Row owner = owner_of(ref.row);
        const std::string_view language = t_.language(ref.row);
        if (analysis::index::beside_code(t_, ref.row)) {
            return false;
        }
        const bool type = analysis::graph::names_type(kind);
        if (used_[node] || is_loaded(ref.file) || kind == NodeKind::module ||
            (owner != SymbolTable::kNoRow && t_.kind[owner] != NodeKind::module) ||
            (type && std::ranges::any_of(of_the_name(snap_, ref.row),
                                         [&](std::uint32_t part) { return used_[part]; }))) {
            return false; // who uses it, loads it or holds it was reached
        }
        // A plain function that nothing names is one that nothing calls.
        return (type || holds_value(kind) || entry_file(language, record.path) ||
                decorated(ref.row)) &&
               !is_a_test(ref.row);
    }

    void find_doubts(std::span<const std::uint32_t> changed) {
        std::vector<bool> doubted(touched_.size(), false);
        // A file by itself is one more only where no definition in it is.
        std::ranges::stable_partition(
            reached_, [&](std::uint32_t node) { return g_.ref(node).row != kNoIndex; });
        for (const auto node : reached_) {
            const auto file = g_.ref(node).file;
            const bool beside_tests = is_test_path(snap_.files()[file]->path);
            if (beside_tests && has_tests(file)) {
                continue; // it is listed, and a runner starts the tests in it
            }
            if (!(g_.ref(node).row == kNoIndex && doubted[file]) && started_outside(node)) {
                doubted[file] = true;
                doubts_.push_back(
                    {node, beside_tests ? DoubtKind::test_support : DoubtKind::entry_point});
            }
        }
        for (const auto node : changed) {
            const auto file = node == kNoIndex ? kNoIndex : g_.ref(node).file;
            if (file == kNoIndex || doubted[file] || left_[file] || has_tests(file) ||
                analysis::index::is_document(snap_.files()[file]->language())) {
                continue;
            }
            doubted[file] = true;
            doubts_.push_back({snap_.file_node(file), is_test_path(snap_.files()[file]->path)
                                                          ? DoubtKind::test_support
                                                          : DoubtKind::unused_file});
        }
        const auto place = [&](const Doubt& doubt) {
            const NodeRef& ref = g_.ref(doubt.node);
            return std::tuple(ref.file, ref.row == kNoIndex ? 0U : t_.start_line[ref.row] + 1,
                              doubt.kind, doubt.node);
        };
        std::ranges::sort(doubts_, {}, place);
    }

    const IndexSnapshot& snap_;
    const QueryGraph& g_;
    const SymbolTable& t_;
    const std::filesystem::path& root_;
    std::uint32_t depth_;
    UsesWalk uses_;
    Entrypoints entrypoints_;
    std::vector<std::uint32_t> seen_; // by node: how far from the change
    std::vector<bool> used_;          // by node reached: something but itself uses it
    std::vector<bool> proven_;        // of those, by a certain edge
    std::vector<bool> touched_;       // by file: something of it was reached
    std::vector<bool> left_;          // by file: something of another file uses it
    std::vector<bool> paired_;        // by file: its `tests` edges were followed
    std::vector<bool> listed_;        // by file
    std::deque<std::uint32_t> queue_;
    std::vector<std::uint32_t> reached_; // in the order they were
    std::size_t read_ = 0;               // of those, whose name was looked for
    /// What each place found is in: one use of many.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> around_;
    std::set<std::uint32_t> unread_; // the files with a name whose places were not all read
    std::vector<Doubt> doubts_;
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
                             std::uint32_t depth, const std::filesystem::path& root) {
    return AffectedWalk(snap, depth, root).run(changed);
}

} // namespace ulsp::indexer
