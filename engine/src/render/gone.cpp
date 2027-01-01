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

std::vector<std::string> gone_lines(const IndexSnapshot& snap, const indexer::Gone& gone) {
    constexpr std::size_t names_shown = 8;
    std::vector<std::string> out;
    std::string unwritten;
    std::size_t none = 0;
    for (const GoneDefinition& each : gone.definitions) {
        if (!each.uses.empty()) {
            out.push_back(each.kind + " " + each.name + " (" + each.path +
                          (each.line == 0 ? "" : ":" + std::to_string(each.line)) +
                          " before the diff" +
                          (each.now.empty() ? "" : ", in " + each.now + " now") +
                          (each.certain ? "" : "; one of the name is still there, and may be it") +
                          "), still written at " + places(snap, each.uses));
        } else if (none++ < names_shown) {
            unwritten += (unwritten.empty() ? "" : ", ") + each.name +
                         (each.certain ? "" : " (which may still be there)");
        }
    }
    if (none != 0) {
        out.push_back(std::to_string(none) + (out.empty() ? "" : " more") +
                      " of which no use was found" +
                      (gone.cut ? " in the files that there was time for: " : ": ") + unwritten +
                      (none > names_shown ? ", ..." : ""));
    }
    return out;
}

std::string gone_count(const indexer::Gone& gone) {
    std::set<std::uint32_t> files;
    std::size_t written = 0;
    std::size_t unclear = 0;
    for (const GoneDefinition& each : gone.definitions) {
        written += each.uses.empty() ? 0U : 1U;
        unclear += each.certain ? 0U : 1U;
        for (const GoneUse& use : each.uses) {
            files.insert(use.file);
        }
    }
    std::string out;
    if (const auto all = gone.definitions.size(); all != 0) {
        const bool one = all == 1;
        out = core::counted(all, "definition") +
              (unclear == all ? " may be gone"
               : one          ? " is gone"
                              : " are gone") +
              (unclear == 0 || unclear == all ? ""
                                              : " (" + std::to_string(unclear) + " perhaps not)");
        out += written != 0 ? ", " + (one ? "" : std::to_string(written) + " of them ") +
                                  "still written in " + core::counted(files.size(), "file")
                            : ", and no use of " + std::string(one ? "it" : "them") + " was found" +
                                  (gone.cut ? " in the files that there was time for" : "");
    }
    const auto unread = gone_unread(gone);
    return out + (out.empty() || unread.empty() ? "" : "; ") + unread;
}

std::string gone_unread(const indexer::Gone& gone) {
    std::string out = gone.unread == 0
                          ? ""
                          : "what the diff takes out of " + core::counted(gone.unread, "file") +
                                " was not looked for in time";
    if (gone.cut) {
        out += out.empty() ? "" : ", and ";
        out += "who still writes what the diff takes away was not looked for in every file in time";
    }
    return out;
}

void add_gone(const IndexSnapshot& snap, const indexer::Gone& gone, JsonOut out) {
    auto& doc = out.doc;
    const auto list = doc.array();
    for (const GoneDefinition& each : gone.definitions) {
        const auto item = doc.object();
        doc.set(item, "name", doc.string(each.name));
        doc.set(item, "kind", doc.string(each.kind));
        doc.set(item, "path", doc.string(each.path));
        doc.set(item, "line", doc.integer(each.line));
        doc.set(item, "certain", doc.boolean(each.certain));
        const auto uses = doc.array();
        for (const GoneUse& use : each.uses) {
            const auto place = doc.object();
            doc.set(place, "path", doc.string(snap.files()[use.file]->path));
            doc.set(place, "line", doc.integer(use.line + 1));
            doc.push(uses, place);
        }
        doc.set(item, "uses", uses);
        doc.push(list, item);
    }
    doc.set(out.data, "gone", list);
    doc.set(out.data, "gone_unread", doc.integer(static_cast<std::int64_t>(gone.unread)));
    doc.set(out.data, "gone_cut", doc.boolean(gone.cut));
}

} // namespace ulsp::render
