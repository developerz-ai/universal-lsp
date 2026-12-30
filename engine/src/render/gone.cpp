#include "engine/render/gone.hpp"

#include "engine/core/count.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string_view>

namespace ulsp::render {
namespace {

using indexer::GoneDefinition;
using indexer::GoneUse;
using indexer::IndexSnapshot;

/// `desk/desk_test.go:8, 12, till/delta_test.go:5, and in 3 more files`.
std::string places(const IndexSnapshot& snap, const std::vector<GoneUse>& uses) {
    constexpr std::size_t files_shown = 8;
    constexpr std::size_t lines_shown = 5;
    std::string out;
    std::size_t files = 0;
    std::size_t lines = 0;
    const GoneUse* last = nullptr;
    for (const GoneUse& use : uses) { // by file, then line
        const bool same = last != nullptr && last->file == use.file;
        if (same && last->line == use.line) {
            continue; // of two users there
        }
        last = &use;
        files += same ? 0U : 1U;
        lines = same ? lines + 1 : 1;
        if (files > files_shown || lines > lines_shown + 1) {
            continue;
        }
        if (lines > lines_shown) {
            out += ", ...";
            continue;
        }
        out += out.empty() ? "" : ", ";
        out += (same ? "" : snap.files()[use.file]->path + ":") + std::to_string(use.line + 1);
    }
    return files <= files_shown
               ? out
               : out + ", and in " + core::counted(files - files_shown, "more file");
}

} // namespace

std::vector<std::string> gone_lines(const IndexSnapshot& snap,
                                    std::span<const GoneDefinition> gone) {
    constexpr std::size_t names_shown = 8;
    std::vector<std::string> out;
    std::string unwritten;
    std::size_t none = 0;
    for (const GoneDefinition& each : gone) {
        if (!each.uses.empty()) {
            out.push_back(each.kind + " " + each.name + " (" + each.path +
                          (each.line == 0 ? "" : ":" + std::to_string(each.line)) +
                          " before the diff), still written at " + places(snap, each.uses));
        } else if (none++ < names_shown) {
            unwritten += (unwritten.empty() ? "" : ", ") + each.name;
        }
    }
    if (none != 0) {
        out.push_back(std::to_string(none) + (out.empty() ? "" : " more") +
                      " that no code writes: " + unwritten + (none > names_shown ? ", ..." : ""));
    }
    return out;
}

std::string gone_count(const indexer::DiffSeeds& changed) {
    std::set<std::uint32_t> files;
    std::size_t written = 0;
    for (const GoneDefinition& each : changed.gone) {
        written += each.uses.empty() ? 0U : 1U;
        for (const GoneUse& use : each.uses) {
            files.insert(use.file);
        }
    }
    std::string out;
    if (!changed.gone.empty()) {
        const auto all = changed.gone.size();
        out = core::counted(all, "definition") + (all == 1 ? " is" : " are") + " gone";
        out += written == 0 ? ", and no code writes " + std::string(all == 1 ? "it" : "them")
                            : ", " + (all == 1 ? "" : std::to_string(written) + " of them ") +
                                  "still written in " + core::counted(files.size(), "file");
    }
    if (changed.gone_unread != 0) {
        out += std::string(out.empty() ? "" : "; ") + "what the diff takes out of " +
               core::counted(changed.gone_unread, "file") + " was not looked for in time";
    }
    return out;
}

void add_gone(const IndexSnapshot& snap, const indexer::DiffSeeds& changed, JsonOut out) {
    auto& doc = out.doc;
    const auto gone = doc.array();
    for (const GoneDefinition& each : changed.gone) {
        const auto item = doc.object();
        doc.set(item, "name", doc.string(each.name));
        doc.set(item, "kind", doc.string(each.kind));
        doc.set(item, "path", doc.string(each.path));
        doc.set(item, "line", doc.integer(each.line));
        const auto uses = doc.array();
        for (const GoneUse& use : each.uses) {
            const auto place = doc.object();
            doc.set(place, "path", doc.string(snap.files()[use.file]->path));
            doc.set(place, "line", doc.integer(use.line + 1));
            doc.push(uses, place);
        }
        doc.set(item, "uses", uses);
        doc.push(gone, item);
    }
    doc.set(out.data, "gone", gone);
    doc.set(out.data, "gone_unread", doc.integer(static_cast<std::int64_t>(changed.gone_unread)));
}

} // namespace ulsp::render
