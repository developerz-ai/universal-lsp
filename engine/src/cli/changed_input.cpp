#include "cli/changed_input.hpp"

#include "engine/cli/answer.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/render/affected.hpp"
#include "engine/render/gone.hpp"

#include <istream>
#include <ostream>

namespace ulsp::cli {

std::vector<std::string> workspace_paths(const Session& s, const std::vector<std::string>& in) {
    std::vector<std::string> out;
    out.reserve(in.size());
    for (const auto& p : in) {
        out.push_back(s.workspace_path(p));
    }
    return out;
}

std::vector<std::string> read_paths(const Session& s, const indexer::IndexSnapshot& snap) {
    std::vector<std::string> out;
    std::size_t doubted = 0;
    std::string first;
    std::string line;
    while (std::getline(s.env().in, line)) {
        if (line.ends_with('\r')) {
            line.pop_back(); // no indexed path ends in one: core::has_control
        }
        if (line.empty()) {
            continue;
        }
        const auto path = core::path_from_utf8(line);
        out.push_back(s.workspace_path(s.root() / path)); // an absolute one stays itself
        if (const auto here = s.workspace_path(path);
            here != out.back() && snap.file_index(here) && doubted++ == 0) {
            first.append(line).append(" is read as ").append(out.back());
            first.append(", not as ").append(here);
        }
    }
    if (doubted != 0) {
        s.env().err << "ulsp: --stdin takes paths from the root of the workspace: " << first
                    << (doubted == 1 ? "" : " (and " + std::to_string(doubted - 1) + " more)")
                    << "; for paths from here, drop --relative or pass them as operands\n";
    }
    return out;
}

indexer::DiffSeeds read_diff(const Session& s, const indexer::IndexSnapshot& snap,
                             const std::string& from) {
    const std::string text = s.read_input(from);
    auto changes =
        indexer::seeds_for_diff(snap, s.root(), text, {.threads = core::default_thread_count()});
    if (changes.files == 0 && text.find_first_not_of(" \t\r\n") != std::string::npos) {
        throw VerbFailure(Exit::usage, "the input of --diff is no unified diff",
                          "pipe `git diff`, or pass paths: `ulsp affected <path>...`");
    }
    return changes;
}

static void set_paths(Session& s, std::string_view field, const std::vector<std::string>& files) {
    auto& d = s.doc();
    const auto list = d.array();
    for (const auto& file : files) {
        d.push(list, d.string(file));
    }
    d.set(s.data(), field, list);
}

std::string note_cut(Session& s, const std::vector<std::string>& files) {
    set_paths(s, "cut", files);
    return render::cut_short(files);
}

std::string note_taken_whole(Session& s, const std::vector<std::string>& files) {
    set_paths(s, "taken_whole", files);
    const auto told = render::taken_whole(files);
    return told.empty() ? "" : told + "\n";
}

void note_gone(Session& s, const indexer::IndexSnapshot& snap, const indexer::DiffSeeds& changed,
               render::Rendered& r) {
    render::add_gone(snap, changed.gone, {s.doc(), s.data()});
    const auto count = render::gone_count(changed.gone);
    if (count.empty()) {
        return;
    }
    std::string lines;
    for (const auto& line : render::gone_lines(snap, changed.gone)) {
        lines += "  gone: " + line + "\n";
    }
    const auto headline = r.summary.size(); // the text begins with it
    r.text.insert(headline + 1, lines);
    r.text.insert(headline, "; " + count);
    r.summary += "; " + count;
}

} // namespace ulsp::cli
