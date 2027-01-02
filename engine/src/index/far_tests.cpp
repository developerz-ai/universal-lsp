#include "index/far_tests.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/association_users.hpp"

#include <string_view>
#include <unordered_map>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;

/// How many times the walk goes from a method to what makes an instance of its class. With one,
/// `CommonLogger#call`, which makes the BodyProxy, is reached and the test that makes the
/// CommonLogger is not. A third finds no more in rack, and in django most of the program.
constexpr int instances = 2;

/// Whether an edge into a class is from what makes an instance of it, or hands it to what does:
/// `use Lock` is a reference. An import alone makes none.
bool makes_one(EdgeKind kind) {
    return kind == EdgeKind::calls || kind == EdgeKind::instantiates ||
           kind == EdgeKind::references || kind == EdgeKind::extends;
}

class FarWalk {
public:
    FarWalk(const IndexSnapshot& snap, std::size_t steps, const std::function<bool()>& stop)
        : snap_(snap), stop_(stop), uses_(snap), associations_(snap), left_(steps),
          seen_(snap.graph().size(), false), met_(snap.files().size(), false) {}

    void reach(std::uint32_t node) {
        if (seen_[node]) {
            return;
        }
        for (const auto twin : snap_.graph().entity(node)) { // a C/C++ function's are one
            seen_[twin] = true;
            meet(snap_.graph().ref(twin).file);
        }
        queue_.push_back(node);
    }

    /// Everything proven edges lead to from what was reached. The types to go on from are left in
    /// `owners`; of `types`, which the last round left, only what makes an instance is followed.
    void run(bool types, std::vector<std::uint32_t>& owners) {
        const std::size_t first = queue_.size();
        for (std::size_t at = done_; at < queue_.size(); ++at) {
            bounded_ = left_ == 0;
            cut_ = stop_ && stop_();
            if (ended()) {
                break;
            }
            const std::uint32_t node = queue_[at];
            auto edges = uses_.users_of(node);
            associations_.follow(node, edges);
            left_ -= std::min(left_, edges.size() + 1);
            for (const QueryEdge& e : edges) {
                if (is_dependency(e.kind) && certain(e) &&
                    (!types || at >= first || makes_one(e.kind))) {
                    reach(e.node);
                }
            }
            if (const auto type = called_unseen(node); type != kNoIndex) {
                owners.push_back(type);
            }
        }
        done_ = queue_.size();
    }

    bool seen(std::uint32_t node) const { return seen_[node]; }

    bool cut() const noexcept { return cut_; }

    bool bounded() const noexcept { return bounded_; }

    bool ended() const noexcept { return cut_ || bounded_; }

    /// The files met since the last call, in that order: the nearest first.
    std::vector<std::uint32_t> files() { return std::exchange(files_, {}); }

    /// All that it came by, once it is done.
    std::vector<std::uint32_t> nodes() { return std::exchange(queue_, {}); }

private:
    void meet(std::uint32_t file) {
        if (!met_[file]) {
            met_[file] = true;
            files_.push_back(file);
        }
    }

    /// The type of method `node` where not every call of it is an edge: another definition has its
    /// name, or it is called by that of the method it overrides. kNoIndex for any other.
    std::uint32_t called_unseen(std::uint32_t node) {
        const auto row = snap_.graph().ref(node).row;
        if (row == kNoIndex) {
            return kNoIndex;
        }
        const auto type = member_of(snap_, row);
        if (type == analysis::index::SymbolTable::kNoRow) {
            return kNoIndex;
        }
        return shared(snap_.symbols().name(row)) || !overridden_by(snap_, node).empty()
                   ? snap_.row_node(type)
                   : kNoIndex;
    }

    /// Whether two functions or methods have the name.
    bool shared(std::string_view name) {
        const auto [known, fresh] = shared_.try_emplace(name, false);
        if (fresh) {
            std::uint32_t one = kNoIndex;
            for (const auto row : snap_.exact(name)) {
                const auto node = snap_.graph().canonical(snap_.row_node(row));
                if (analysis::graph::callable(snap_.symbols().kind[row]) && node != one) {
                    known->second = one != kNoIndex;
                    one = node;
                }
                if (known->second) {
                    break;
                }
            }
        }
        return known->second;
    }

    const IndexSnapshot& snap_;
    const std::function<bool()>& stop_;
    UsesWalk uses_;
    AssociationUsers associations_;
    std::size_t left_;       // of the steps
    std::vector<bool> seen_; // by node
    std::vector<bool> met_;  // by file
    std::unordered_map<std::string_view, bool> shared_;
    std::vector<std::uint32_t> queue_;
    std::vector<std::uint32_t> files_;
    std::size_t done_ = 0;
    bool cut_ = false;
    bool bounded_ = false;
};

} // namespace

FarTests tests_to_the_end(const IndexSnapshot& snap, const TestFiles& tests,
                          std::span<const std::uint32_t> seeds, std::size_t steps,
                          const std::function<bool()>& stop) {
    FarTests out;
    FarWalk walk(snap, steps, stop);
    for (const auto seed : seeds) {
        walk.reach(seed);
    }
    for (const auto seed : seeds) {
        for (const QueryEdge& e : overriders_of(snap, seed)) {
            if (certain(e)) {
                walk.reach(e.node); // their tests are of what it promises
            }
        }
    }
    std::vector<std::uint32_t> owners;
    walk.run(false, owners);
    for (const auto file : walk.files()) {
        if (tests.reached(file, [&](std::uint32_t test) { return walk.seen(test); })) {
            out.proven.push_back(file);
        }
    }
    for (int i = 0; i < instances && !walk.ended(); ++i) {
        for (const auto type : std::exchange(owners, {})) {
            walk.reach(type);
        }
        walk.run(true, owners);
    }
    for (const auto file : walk.files()) {
        if (tests.runs_by_path(file)) {
            out.by_instance.push_back(file);
        }
    }
    out.cut = walk.cut();
    out.bounded = walk.bounded();
    out.nodes = walk.nodes();
    return out;
}

} // namespace ulsp::indexer
