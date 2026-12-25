// `ulsp affected`: the test files to run for a change. What it prints is a list that is safe to
// run (engine/index/affected.hpp), so a pipeline needs no case for "it does not know". Exit 1 says
// that a test may be missing all the same. A test that reads a document is the one kind that no
// code ties to the change: a line on stderr says so when a document is what changed.
#include "analysis/index/beside_code.hpp"
#include "cli/changed_input.hpp"
#include "cli/verbs.hpp"
#include "engine/core/count.hpp"
#include "engine/index/affected.hpp"
#include "engine/render/answers.hpp"
#include "engine/workspace/config.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <span>
#include <sstream>
#include <tuple>

namespace ulsp::cli {
namespace {

using indexer::Doubt;
using indexer::DoubtKind;
using indexer::IndexSnapshot;

/// `function main (src/main.ts:5)`.
std::string place(const IndexSnapshot& snap, std::uint32_t node) {
    const auto v = indexer::view(snap, node);
    return v.kind + (v.name.empty() ? "" : " " + v.name) + " (" + v.path +
           (v.row ? ":" + std::to_string(v.line) : "") + ")";
}

/// Whether certain edges alone lead there.
bool proven(const Doubt& doubt) {
    return doubt.hops != indexer::kNoIndex;
}

/// Doubt::guessed by its name, a file by its path; empty where nothing was guessed.
std::string guessed(const IndexSnapshot& snap, const Doubt& doubt) {
    if (proven(doubt) || doubt.guessed == indexer::kNoIndex) {
        return {};
    }
    auto v = indexer::view(snap, doubt.guessed);
    return v.row ? std::move(v.name) : std::move(v.path);
}

std::string why(const IndexSnapshot& snap, const Doubt& doubt, bool outside_declared) {
    const std::string at = place(snap, doubt.node);
    std::string reaches =
        "the change " + std::string(proven(doubt) ? "reaches " : "may reach ") + at;
    if (const auto by = guessed(snap, doubt); !by.empty()) {
        reaches += " by a guessed use of `" + by + "`";
    }
    switch (doubt.kind) {
    case DoubtKind::unused_file:
        return "nothing indexed uses the changed " + at;
    case DoubtKind::entry_point:
        return reaches + (outside_declared
                              ? ", which [affected] outside names the tests to run for"
                              : ", which a request, a process or a framework may start");
    case DoubtKind::test_support:
        return reaches + ", which a test framework loads and no test names";
    case DoubtKind::unread_uses:
        return "more places spell the name of " + at + " than were read";
    }
    return "";
}

/// Why the list is every test file: the reason that says most, and how many others were met.
/// First what was changed itself, then what it leads to: what is proven, the nearest of that, and
/// then what a guess leads to, which most of a program is.
std::string reason(const IndexSnapshot& snap, const std::vector<std::string>& unknown,
                   const std::vector<Doubt>& doubts, bool outside_declared) {
    const auto rank = [](const Doubt& doubt) {
        const int kind = doubt.kind == DoubtKind::unused_file    ? 0
                         : doubt.kind == DoubtKind::entry_point  ? 1
                         : doubt.kind == DoubtKind::test_support ? 2
                                                                 : 3;
        return std::tuple(kind == 3, !proven(doubt), kind, doubt.hops);
    };
    const std::string first =
        unknown.empty() ? why(snap, *std::ranges::min_element(doubts, {}, rank), outside_declared)
                        : unknown.front() + " is not indexed, so what depends on it is unknown";
    const auto others = unknown.size() + doubts.size() - 1;
    return first + (others == 0 ? "" : " (and " + core::counted(others, "more reason") + ")");
}

/// The changed documents. A test may read one, and nothing the index has says which test.
std::vector<std::string> documents(const IndexSnapshot& snap,
                                   std::span<const std::uint32_t> changed) {
    std::set<std::string> out;
    for (const auto node : changed) {
        const auto file = node == indexer::kNoIndex ? node : snap.graph().ref(node).file;
        if (file != indexer::kNoIndex &&
            analysis::index::is_document(snap.files()[file]->language())) {
            out.emplace(snap.files()[file]->path);
        }
    }
    return {out.begin(), out.end()};
}

rpc::MutVal strings(rpc::MutDoc& d, const std::vector<std::string>& all) {
    const auto arr = d.array();
    for (const auto& each : all) {
        d.push(arr, d.string(each));
    }
    return arr;
}

/// The fields of `--json` beside those of the list.
void set_fields(Session& s, const IndexSnapshot& snap, const indexer::AffectedTests& tests,
                const std::vector<std::string>& unknown, const std::vector<std::string>& unseen,
                const std::vector<std::string>& read) {
    auto& d = s.doc();
    d.set(s.data(), "all", d.boolean(tests.all));
    d.set(s.data(), "sure", strings(d, tests.sure));
    d.set(s.data(), "deeper", d.boolean(tests.deeper));
    d.set(s.data(), "not_indexed", strings(d, unknown));
    d.set(s.data(), "tests_not_indexed", strings(d, unseen));
    d.set(s.data(), "documents", strings(d, read));
    const auto doubts = d.array();
    for (const auto& doubt : tests.doubts) {
        const auto item = render::node_json(d, snap, doubt.node);
        d.set(item, "why", d.string(indexer::to_string(doubt.kind)));
        d.set(item, "proven", d.boolean(proven(doubt)));
        if (const auto by = guessed(snap, doubt); !by.empty()) {
            d.set(item, "guessed", d.string(by));
        }
        d.push(doubts, item);
    }
    d.set(s.data(), "doubts", doubts);
    d.set(s.data(), "no_test_rule",
          strings(d, indexer::TestFiles(snap).languages_without_a_rule()));
}

} // namespace

Answer verb_affected(Session& s) {
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    const auto& args = s.args();
    std::vector<std::string> files = workspace_paths(s, args.positional);
    if (args.has("--stdin")) {
        const auto listed = read_paths(s, *snap);
        files.insert(files.end(), listed.begin(), listed.end());
    }
    std::vector<std::uint32_t> seeds;
    std::vector<std::string> unknown;
    if (const auto diff = args.value("--diff")) {
        seeds = indexer::seeds_for_changes(*snap, read_diff(s, *diff), unknown);
    }
    const auto more = indexer::seeds_for_files(*snap, files, unknown);
    seeds.insert(seeds.end(), more.begin(), more.end());

    indexer::AffectedAsk ask;
    if (args.has("--depth")) {
        ask.depth = static_cast<std::uint32_t>(args.number("--depth"));
    }
    ask.unknown = !unknown.empty();
    ask.reasons = args.has("--json");
    const auto config = workspace::Config::load(s.root(), "");
    if (const auto& outside = config.affected_outside()) {
        ask.outside_declared = true;
        ask.outside = *outside;
        const auto& outside_text = config.affected_outside_text();
        const auto indexed = indexer::TestFiles(*snap).all();
        if (!ask.outside.empty() && std::ranges::none_of(indexed, [&](const std::string& path) {
                return std::ranges::any_of(ask.outside, [&](const workspace::PathPattern& pattern) {
                    return pattern.matches(path, false);
                });
            })) {
            std::ostringstream patterns;
            for (const auto& pattern : outside_text) {
                if (!patterns.str().empty()) {
                    patterns << ", ";
                }
                patterns << pattern;
            }
            throw VerbFailure(
                Exit::unusable,
                "[affected] outside pattern '" + patterns.str() + "' matches no indexed test file",
                "name a directory of test files that exists, or rename the directory to the "
                "pattern");
        }
    }
    const auto tests = indexer::affected_tests(*snap, seeds, s.root(), ask);
    const std::size_t limit = args.number("--limit");
    Answer a;
    a.raw = true;
    const auto list =
        render::path_list(tests.all ? "test files, every one the index knows" : "affected tests",
                          tests.files, limit, {s.doc(), s.data()});
    a.text = list.text;
    a.summary = list.summary;
    auto& err = s.env().err;
    if (tests.all) {
        const auto because = reason(*snap, unknown, tests.doubts, ask.outside_declared);
        a.summary += ": " + because;
        err << "ulsp: every test file is listed: " << because << '\n';
    } else if (ask.outside_declared && !tests.doubts.empty()) {
        const auto because = reason(*snap, unknown, tests.doubts, ask.outside_declared);
        a.summary += ": " + because;
        err << "ulsp: " << because << '\n';
    }
    const auto read = documents(*snap, seeds);
    if (!tests.all && !read.empty()) {
        err << "ulsp: a test that reads " << read.front()
            << (read.size() == 1
                    ? ""
                    : " or " + core::counted(read.size() - 1, "other changed document"))
            << " is not looked for\n";
    }

    // What even that list may miss. A changed file that is not indexed yet may be a test, or lead
    // to one: the note on those is Session's.
    a.exit = snap->status().pending == 0 ? Exit::ok : Exit::verdict_false;
    const auto misses = [&](const std::string& what) {
        err << "ulsp: " << what << '\n';
        a.exit = Exit::verdict_false;
    };
    std::vector<std::string> unseen;
    std::ranges::copy_if(unknown, std::back_inserter(unseen), [&](const std::string& path) {
        return indexer::TestFiles(*snap).may_be_unseen(s.root(), path);
    });
    for (const auto& path : unseen) {
        misses("not listed, for the index does not have it: " + path +
               " was changed and may be a test");
    }
    if (tests.all && tests.files.empty()) {
        misses("the index knows no test file here");
    }
    if (tests.files.size() > limit) {
        misses(std::to_string(limit) + " of " + std::to_string(tests.files.size()) +
               " test files are listed: --limit cut the others");
    }
    if (tests.deeper && !tests.all) {
        misses("more depends on the change beyond --depth " + args.text("--depth") +
               ": a test there is not listed");
    }
    set_fields(s, *snap, tests, unknown, unseen, read);
    return a;
}

} // namespace ulsp::cli
