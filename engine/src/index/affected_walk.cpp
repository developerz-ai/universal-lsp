#include "index/affected_walk.hpp"

#include "index/implied_uses.hpp"
#include "index/name_subject.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::SymbolTable;

/// Places of one name that are followed. A name with more is a doubt.
constexpr std::size_t most_uses = 200;

/// Whether all that ties the two is a name: `x.call`, where nobody knows what `x` is.
bool only_spells(const QueryEdge& e) {
    return analysis::graph::is_candidate(e.kind) &&
           !analysis::graph::means_one_of(e.kind, e.provenance);
}

} // namespace

AffectedWalk::AffectedWalk(const IndexSnapshot& snap, const std::filesystem::path& root,
                           const TestFiles& tests, ProgramStarts& starts, const AffectedAsk& ask)
    : snap_(snap), g_(snap.graph()), t_(snap.symbols()), tests_(tests), starts_(starts), ask_(ask),
      uses_(snap), names_(snap), made_(snap, starts, names_),
      disk_{.root = root, .expired = ask.expired}, shapes_(snap, disk_, time_),
      seen_(g_.size(), kNoIndex), followed_(g_.size(), false), guessed_(g_.size(), kNoIndex),
      used_(g_.size(), false), proven_(g_.size(), false), in_program_(g_.size(), false),
      touched_(snap.files().size(), false), left_(snap.files().size(), false),
      paired_(snap.files().size(), false) {}

void AffectedWalk::start(std::uint32_t node) {
    reach(node, 0);
    for (const QueryEdge& e : overriders_of(snap_, node)) {
        reach(e.node, 0);
    }
}

/// The type of `file` that `gone` was a member of and that is still there; kNoRow for none.
static AffectedWalk::Row still_there(const IndexSnapshot& snap, std::uint32_t file,
                                     const GoneDefinition& gone) {
    const auto& t = snap.symbols();
    for (const auto row : snap.rows_of_file(file)) {
        const std::string_view type = t.qualified_name(row);
        if (!analysis::graph::names_type(t.kind[row]) || !gone.name.starts_with(type)) {
            continue;
        }
        const auto rest = std::string_view(gone.name).substr(type.size());
        const auto name = rest.find_first_not_of(".:#\\");
        if (name != 0 && name != std::string_view::npos &&
            rest.find_first_of(".:#\\", name) == std::string_view::npos) {
            return row;
        }
    }
    return SymbolTable::kNoRow;
}

void AffectedWalk::start(const GoneDefinition& gone) {
    const auto file = snap_.file_index(gone.path);
    // Who has one reaches the name of the class, as of a member that is there (had_by_name). Yet
    // who writes the name of this one breaks for sure if it is the one that is meant, however the
    // test came by what it calls it on: that is no guess among many to leave out.
    if (const Row type = file ? still_there(snap_, *file, gone) : SymbolTable::kNoRow;
        type != SymbolTable::kNoRow && made_.holds(type)) {
        hold(snap_.row_node(type), 0, kNoIndex);
    }
    for (const GoneUse& use : gone.uses) {
        if (file && use.file != *file) {
            left_[*file] = true;
        }
        if (ask_.depth == 0) {
            deeper_ = true;
        } else {
            reach(use.user, 1);
        }
    }
}

/// `node` runs, or may, what was changed.
void AffectedWalk::reach(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed) {
    if (seen_[node] == kNoIndex) {
        mark(node, depth, guessed);
        queue_.push_back(node);
    }
}

/// The same for what is no hop away: who holds `node` is as near as it is. One that was reached
/// from further away, and waits, is as near too: a hop less leads from it to more.
void AffectedWalk::hold(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed) {
    if (node == kNoIndex || followed_[node] || seen_[node] <= depth) {
        return;
    }
    mark(node, depth, seen_[node] == kNoIndex ? guessed : guessed_[node]);
    queue_.push_front(node);
}

void AffectedWalk::mark(std::uint32_t node, std::uint32_t depth, std::uint32_t guessed) {
    for (const auto twin : g_.entity(node)) { // a C/C++ function's are one
        seen_[twin] = depth;
        guessed_[twin] = guessed;
        touched_[g_.ref(twin).file] = true;
    }
}

/// From `node`, which is `depth` hops away, to one that uses it, `proven` or by its name.
void AffectedWalk::used_by(std::uint32_t node, std::uint32_t user, std::uint32_t depth,
                           bool proven) {
    if (inside(user, node)) {
        return; // recursion, and a job that starts itself again
    }
    if (!proven && of_a_test(node) &&
        (is_member(g_.ref(node).row) || !tests_.either(g_.ref(user).file))) {
        return; // read_names() says why
    }
    used_[node] = true;
    in_program_[node] = in_program_[node] || !tests_.either(g_.ref(user).file);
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

bool AffectedWalk::used_by_name(Row type) {
    return std::ranges::any_of(names_.of(type), [&](std::uint32_t part) { return used_[part]; });
}

bool AffectedWalk::inside(std::uint32_t node, std::uint32_t around) const {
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

void AffectedWalk::follow() {
    while (!queue_.empty()) {
        const auto node = queue_.front();
        queue_.pop_front();
        if (followed_[node]) {
            continue; // hold() had it wait twice
        }
        for (const auto twin : g_.entity(node)) {
            followed_[twin] = true;
        }
        reached_.push_back(node);
        const bool by_name = had_by_name(node);
        // A set of candidates is given once: who leaves it must not take it from who needs it.
        for (const QueryEdge& e : uses_.users_of(node, by_name ? 2U : 1U)) {
            if (is_dependency(e.kind) && !(by_name && only_spells(e))) {
                proven_[node] = proven_[node] || (certain(e) && !inside(e.node, node));
                used_by(node, e.node, seen_[node], certain(e));
            }
        }
        used_by_shape(node);
        for (const auto twin : g_.entity(node)) {
            // Who loads the file has what a decorator in it gave the node to.
            held_by(twin, seen_[node], proven_[node] && !handed_out(node));
        }
        for (const auto other : names_.maybe_twins(node)) { // what uses it says so
            used_[node] = left_[g_.ref(node).file] = true;
            proven_[node] = true;
            hold(other, seen_[node], guessed_[node]);
        }
    }
}

/// Who uses a type that the class of `node` has the members of, and may be given one: no edge leads
/// from the class to that type, as one does to a base.
void AffectedWalk::used_by_shape(std::uint32_t node) {
    const auto stood_for = shapes_.stood_for(node);
    if (!stood_for) {
        not_all_read(node);
        return;
    }
    for (const auto asked : *stood_for) {
        for (const QueryEdge& e : g_.entity_in(asked)) {
            if (is_dependency(e.kind)) {
                used_by(node, e.node, seen_[node]);
            }
        }
    }
}

/// Not all that may use `node` was looked at: whoever loads its file may.
void AffectedWalk::not_all_read(std::uint32_t node) {
    const auto file = g_.ref(node).file;
    if (unread_.insert(file).second) {
        unread_names_.push_back({node, DoubtKind::unread_uses}); // one says it
    }
    hold(snap_.file_node(file), seen_[node], guessed_[node]);
}

/// Who can run `node` without writing its name.
void AffectedWalk::held_by(std::uint32_t node, std::uint32_t depth, bool proven) {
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

bool AffectedWalk::is_member(Row row) const {
    if (row == kNoIndex) {
        return false;
    }
    const Row owner = owner_of(row);
    return owner != SymbolTable::kNoRow &&
           (analysis::graph::names_type(t_.kind[owner]) || t_.kind[row] == NodeKind::method);
}

/// Whether who runs `node` reaches the name of its class, which the walk follows (held_by). Where
/// its own name is spelled says nothing more then.
bool AffectedWalk::had_by_name(std::uint32_t node) {
    const Row row = g_.ref(node).row;
    return is_member(row) && made_.of_member(node, owner_of(row));
}

bool AffectedWalk::handed_out(std::uint32_t node) {
    const NodeRef ref = g_.ref(node);
    return ref.row != kNoIndex && !in_program_[node] && !tests_.either(ref.file) &&
           !is_member(ref.row) && starts_.decorated(ref.row);
}

/// Whether the string at `use` has the path of `node`, and not its name alone:
/// `"pkg.runner.Runner"` for the `Runner` of pkg/runner.py.
bool AffectedWalk::by_its_path(std::uint32_t node, const NameUse& use) const {
    const NodeRef ref = g_.ref(node);
    const std::string_view path = snap_.files()[ref.file]->path;
    const auto file = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    const auto stem = std::string(file.substr(0, file.find('.')));
    return use.code.find(stem + "." + std::string(t_.name(ref.row))) != std::string::npos;
}

AffectedWalk::Row AffectedWalk::owner_of(Row row) const {
    const auto [known, fresh] = owners_.try_emplace(row, SymbolTable::kNoRow);
    if (fresh) {
        const Row type = member_of(snap_, row);
        known->second = type != SymbolTable::kNoRow ? type : t_.parent[row];
    }
    return known->second;
}

bool AffectedWalk::read_names() {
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
            if (!is_member(row)) {
                others.push_back(node);
                if (runs_jsx(snap_, row)) {
                    run_by_jsx(node);
                }
            } else if (!had_by_name(node)) {
                members.push_back(node);
            }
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

void AffectedWalk::look(const std::vector<std::uint32_t>& asked,
                        const std::function<bool(std::uint32_t, std::uint32_t)>& settled) {
    const NameScan scan{.root = disk_.root,
                        .limit = most_uses,
                        .threads = ask_.threads,
                        .expired = ask_.expired,
                        .indexed_words = true,
                        .settled = settled};
    const auto uses = unexplained_uses(snap_, asked, scan);
    for (std::size_t i = 0; i < asked.size(); ++i) {
        if (uses[i].more || !uses[i].complete) {
            not_all_read(asked[i]);
        }
        for (const auto* places : {&uses[i].unexplained, &uses[i].along, &uses[i].aliases,
                                   &uses[i].elsewhere, &uses[i].taken}) {
            used_at(asked[i], *places);
        }
        for (const UnreadFile& each : uses[i].passed_over) { // all of it may be a use
            if (const auto at = snap_.file_index(each.path)) {
                used_at(asked[i], *at, 0);
            } else {
                too_large_.insert(each.path);
            }
        }
        // `MIDDLEWARE = ["app.Guard"]`: what nothing proven calls is called by it. So is a class
        // whose methods are looked for by its name alone, and whatever its path is written of:
        // `send("pkg.tasks.price")` runs it beside those that call it.
        const Row row = g_.ref(asked[i]).row;
        if (holds_value(t_.kind[row])) {
            continue;
        }
        const bool any = !proven_[asked[i]] || made_.holds(row);
        auto quoted = uses[i].quoted;
        std::erase_if(quoted, [&](const NameUse& use) {
            return (!any && !by_its_path(asked[i], use)) ||
                   (use.file == g_.ref(asked[i]).file && // `@task(name="price")` on `price`
                    starts_.in_a_decorator(row, use.begin));
        });
        used_at(asked[i], quoted);
    }
}

void AffectedWalk::used_at(std::uint32_t node, const std::vector<NameUse>& places) {
    for (const auto& use : places) {
        if (!only_loads(snap_, use)) {
            used_at(node, use.file, use.begin);
        }
    }
}

/// Each file with an element in it may be one that the compiler has `node` called for.
void AffectedWalk::run_by_jsx(std::uint32_t node) {
    if (!jsx_) {
        jsx_ = files_with_jsx(snap_, disk_.root, ask_.expired);
    }
    for (const auto file : *jsx_) {
        used_by(node, snap_.file_node(file), seen_[node]);
    }
}

void AffectedWalk::used_at(std::uint32_t node, std::uint32_t file, std::uint32_t begin) {
    if (const auto user = around(file, begin); user != kNoIndex) {
        used_by(node, user, seen_[node]);
    }
}

/// What the code at `begin` is in.
std::uint32_t AffectedWalk::around(std::uint32_t file, std::uint32_t begin) {
    const auto row = [&] {
        const std::scoped_lock lock(rows_mutex_);
        return rows_in_.try_emplace(file, snap_, file).first->second.at(begin);
    }();
    return row ? snap_.row_node(*row) : snap_.file_node(file);
}

std::optional<bool> AffectedWalk::leaves(std::uint32_t file) const {
    std::vector<std::uint32_t> members;
    for (const auto node : reached_) {
        const NodeRef& ref = g_.ref(node);
        if (ref.file == file && ref.row != kNoIndex && is_member(ref.row)) {
            members.push_back(node);
        }
    }
    const auto uses = unexplained_uses(snap_, members,
                                       {.root = disk_.root,
                                        .limit = most_uses,
                                        .threads = ask_.threads,
                                        .expired = ask_.expired,
                                        .indexed_words = true});
    const bool found = std::ranges::any_of(uses, [&](const NameUses& each) {
        return std::ranges::any_of(each.unexplained,
                                   [&](const NameUse& use) { return use.file != file; });
    });
    const bool whole = std::ranges::all_of(uses, [](const NameUses& each) {
        return each.complete && !each.more && each.passed_over.empty();
    });
    return found || whole ? std::optional(found) : std::nullopt;
}

bool AffectedWalk::of_a_test(std::uint32_t node) const {
    const NodeRef ref = g_.ref(node);
    const bool factory = ref.row != kNoIndex && t_.kind[ref.row] == NodeKind::section &&
                         tests_.provides(ref.row); // no program says its name
    return factory || (tests_.by_path(ref.file) && tests_.has(ref.file));
}

} // namespace ulsp::indexer
