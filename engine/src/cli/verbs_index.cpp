// Index lifecycle verbs: init, sync, index --rebuild, index snapshot, settle,
// status. Only init and sync write the in-repo marker (ADR 0014).
#include "cli/verbs.hpp"
#include "engine/cache/marker.hpp"
#include "engine/cache/snapshot_export.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/crash/files.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/render/left_out.hpp"
#include "engine/version.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <ranges>
#include <string>
#include <system_error>
#include <vector>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;
using indexer::LoadReport;

enum class Mode : std::uint8_t { init, sync, rebuild, settle };

std::string_view source_name(LoadReport::Source source) {
    switch (source) {
    case LoadReport::Source::none:
        return "none";
    case LoadReport::Source::own:
        return "own";
    case LoadReport::Source::base:
        return "base";
    }
    return "none";
}

/// What the index leaves out, under a heading; "" when nothing is.
std::string left_out_section(const indexer::IndexStatus& status) {
    if (status.left_out == nullptr || status.left_out->empty()) {
        return {};
    }
    return "left out of the index (a line under [index] in ulsp.toml brings one back):\n" +
           render::left_out_lines(*status.left_out, "  ");
}

/// What was read in part or not at all, a file whose references took too long among it: the graph
/// lacks what is in there, and nobody would look for that in a log.
std::string problem_lines(const std::vector<std::string>& problems) {
    constexpr std::size_t shown = 5;
    std::string out;
    for (const auto& problem : problems | std::views::take(shown)) {
        out += "note: " + problem + "\n";
    }
    if (problems.size() > shown) {
        out += "note: +" + std::to_string(problems.size() - shown) + " more, with --json\n";
    }
    return out;
}

/// The directories and files that the walk could not read, each with why.
std::vector<std::string> not_read(const indexer::WorkspaceIndex& index) {
    std::vector<std::string> out;
    if (const auto* ws = index.workspace()) {
        for (const auto& [path, why] : ws->status().problems) {
            out.push_back((path.empty() ? "." : path) + ": " + why);
        }
    }
    return out;
}

Answer update(Session& s, Mode mode) {
    const auto start = s.env().clock.now();
    auto& index = s.open_for_update(mode == Mode::rebuild);
    // init and rebuild report what the index holds, which needs its body; a
    // no-op sync must stay cheap and never decodes it.
    const bool counts = mode == Mode::init || mode == Mode::rebuild;
    if (counts) {
        index.load_answers(); // first: one that is damaged is gone with it, and built anew here
    }
    const auto report = index.settle();
    const auto written = index.checkpoint();
    const bool complete = index.complete();
    bool marker = false;
    if (mode != Mode::settle && !s.args().has("--no-marker")) {
        try {
            cache::write_marker(s.root(), {cache::marker_format, std::string(version_string()),
                                           s.cache_dir().string(), index.epoch(), complete});
            marker = true;
        } catch (const cache::MarkerRefused& e) { // the index is whole all the same, and answers
            s.env().err << "note: no marker was written, which only `ulsp status --strict` and "
                           "tools that look for one need: "
                        << e.problem() << "; --no-marker asks for none\n";
        }
    }
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(s.env().clock.now() - start).count();
    const auto snap_ptr = index.snapshot();
    const auto& snap = *snap_ptr;
    s.attach_index(snap, counts, counts);
    auto& d = s.doc();
    const auto& load = index.load_report();
    d.set(s.data(), "changed", d.integer(static_cast<std::int64_t>(report.changed)));
    d.set(s.data(), "parsed", d.integer(static_cast<std::int64_t>(report.parsed)));
    d.set(s.data(), "reused", d.integer(static_cast<std::int64_t>(report.reused)));
    d.set(s.data(), "resolved", d.integer(static_cast<std::int64_t>(report.apply.files_resolved)));
    d.set(s.data(), "loaded_from", d.string(source_name(load.source)));
    d.set(s.data(), "discarded", d.string(load.discarded));
    d.set(s.data(), "checkpoint_bytes", d.integer(static_cast<std::int64_t>(written.value_or(0))));
    d.set(s.data(), "elapsed_ms", d.integer(ms));
    d.set(s.data(), "complete", d.boolean(complete));
    d.set(s.data(), "marker", d.boolean(marker));
    std::vector<std::string> problems;
    std::ranges::transform(report.apply.problems, std::back_inserter(problems),
                           &indexer::ApplyStats::Problem::what);
    const auto of_this_run = static_cast<std::ptrdiff_t>(problems.size());
    std::ranges::move(not_read(index), std::back_inserter(problems));
    const auto listed = d.array();
    for (const std::string& problem : problems) {
        d.push(listed, d.string(problem));
    }
    d.set(s.data(), "problems", listed);
    if (!counts) { // a sync may run after each save: what stays as it is, it says in --json
        problems.erase(problems.begin() + of_this_run, problems.end());
    }
    d.set(s.data(), "resolved_anew", d.string(report.apply.resolved_anew));

    Answer a;
    a.exit = complete ? Exit::ok : Exit::verdict_false;
    const std::string changed = "changed " + std::to_string(report.changed) + " files";
    switch (mode) {
    case Mode::sync:
        a.summary = changed;
        break;
    case Mode::settle:
        a.summary = "settled at epoch " + std::to_string(index.epoch()) + " (" + changed + ")";
        break;
    case Mode::init:
    case Mode::rebuild:
        a.summary = "indexed " + std::to_string(snap.files().size()) + " files, " +
                    std::to_string(snap.symbol_count()) + " symbols in " + std::to_string(ms) +
                    " ms (" + changed + ")";
        if (const std::string none = no_code_note(index, snap.files(), snap.languages());
            !none.empty()) {
            a.summary += "; " + none;
        }
        break;
    }
    if (!complete) {
        a.summary += "; incomplete: some files were superseded mid-index";
        a.next.emplace_back("ulsp sync " + core::shell_word(s.root().string()));
    }
    if (counts || !problems.empty()) {
        a.text = a.summary + "\n" + (counts ? left_out_section(snap.status()) : std::string()) +
                 problem_lines(problems);
        a.lists_left_out = counts;
    }
    return a;
}

} // namespace

std::string no_code_note(const indexer::WorkspaceIndex& index,
                         std::span<const indexer::RecordPtr> indexed,
                         const analysis::parse::LanguageRegistry& languages) {
    constexpr std::size_t shown = 3;
    if (index.workspace() == nullptr || !index.pending().empty() || // one of those may be code
        indexer::holds_code(indexed, languages)) {
        return {};
    }
    const auto kinds = indexer::unread_kinds(index.workspace()->files(), indexed);
    std::string seen;
    for (const auto& kind : kinds | std::views::take(shown)) {
        seen += (seen.empty() ? "" : ", ") + std::to_string(kind.files) + " " + kind.name;
    }
    return "no file here is in a programming language ulsp reads" +
           (seen.empty() ? std::string()
                         : " (seen: " + seen +
                               (kinds.size() > shown
                                    ? ", +" + std::to_string(kinds.size() - shown) + " more kinds"
                                    : "") +
                               ")");
}

Answer verb_snapshot(Session& s) {
    fs::path to = s.args().positional.front();
    if (to.is_relative()) {
        to = s.env().cwd / to;
    }
    s.build_after_an_update();
    std::error_code ec;
    if (!fs::exists(s.cache_dir() / cache::index_file, ec)) {
        throw VerbFailure(Exit::unusable, "no index for " + s.root().string(),
                          "run `ulsp init " + core::shell_word(s.root().string()) + "`");
    }
    std::unique_ptr<cache::OverlayBase> base;
    indexer::FactsLookup lookup;
    try {
        if (const auto meta = cache::read_meta(s.cache_dir()); !meta.base_dir.empty()) {
            base = cache::OverlayBase::open(meta.base_dir);
            lookup = base->lookup();
        }
        const auto result = cache::export_snapshot(s.cache_dir(), to, lookup);
        auto& d = s.doc();
        d.set(s.data(), "dir", d.path(to));
        d.set(s.data(), "epoch", d.integer(static_cast<std::int64_t>(result.meta.epoch)));
        d.set(s.data(), "sequence", d.integer(static_cast<std::int64_t>(result.meta.sequence)));
        d.set(s.data(), "linked", d.boolean(result.linked));
        Answer a;
        a.summary = "snapshot of epoch " + std::to_string(result.meta.epoch) + " at " +
                    to.string() + (result.linked ? " (hardlinked)" : " (copied)") +
                    "; in another checkout, `ulsp sync --base " + core::shell_word(to.string()) +
                    "` starts from it";
        return a;
    } catch (const cache::CacheRejected& e) {
        throw VerbFailure(Exit::unusable, e.problem(),
                          "run `ulsp init " + core::shell_word(s.root().string()) + "`");
    }
}

Answer verb_init(Session& s) {
    return update(s, Mode::init);
}

Answer verb_sync(Session& s) {
    return update(s, Mode::sync);
}

Answer verb_settle(Session& s) {
    return update(s, Mode::settle);
}

Answer verb_rebuild(Session& s) {
    return update(s, Mode::rebuild);
}

Answer verb_status(Session& s) {
    const auto marker = cache::read_marker(s.root());
    auto& d = s.doc();
    const auto m = d.object();
    d.set(m, "path", d.path(cache::marker_path(s.root())));
    d.set(m, "present", d.boolean(marker.marker.has_value()));
    d.set(m, "complete", d.boolean(cache::usable(marker)));
    if (marker.marker) {
        d.set(m, "engine_version", d.string(marker.marker->engine_version));
        d.set(m, "epoch", d.integer(static_cast<std::int64_t>(marker.marker->epoch)));
    } else {
        d.set(m, "problem", d.string(marker.problem));
    }
    d.set(s.data(), "marker", m);

    auto& index = s.open_as_it_is();
    const auto snap = index.snapshot();
    s.attach_index(*snap, true, true);
    const std::size_t pending = snap->status().pending;
    const bool fresh = pending == 0;
    Answer a;
    a.summary = std::string("index ") + (fresh ? "fresh" : "stale") + ": " +
                std::to_string(snap->files().size()) + " files, " +
                std::to_string(snap->symbol_count()) + " symbols, epoch " +
                std::to_string(snap->status().epoch) + ", " + std::to_string(pending) + " pending";
    a.text = a.summary + "\ncache:  " + s.cache_dir().string() + "\nmarker: " +
             (marker.marker ? cache::marker_path(s.root()).string() +
                                  (cache::usable(marker) ? " (complete)" : " (incomplete)") +
                                  cache::other_writer(*marker.marker, s.cache_dir())
                            : marker.problem) +
             "\n" + left_out_section(snap->status()) + problem_lines(not_read(index));
    a.lists_left_out = true;
    if (!fresh) {
        a.next.push_back("ulsp sync " + core::shell_word(s.root().string()));
    }
    if (!cache::usable(marker)) {
        a.next.push_back("ulsp init " + core::shell_word(s.root().string()));
    }
    if (const auto crash =
            crash::new_crash_notice(crash::crash_dir(cache::cache_base(s.env().cache)))) {
        a.text += *crash + "\n";
        a.next.emplace_back("ulsp report");
        d.set(s.data(), "crash", d.string(*crash));
    }
    const bool strict = s.args().has("--strict");
    a.exit = strict && (!fresh || !cache::usable(marker)) ? Exit::verdict_false : Exit::ok;
    return a;
}

} // namespace ulsp::cli
