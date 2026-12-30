#include "mcp/tools/move_notes.hpp"

#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "mcp/tools/bounded_lists.hpp"

namespace ulsp::mcp::detail {
namespace {

using edit::OpenImport;
using edit::PathMention;

class Notes {
public:
    Notes(const indexer::IndexSnapshot& snap, std::size_t most) : snap_(snap), most_(most) {}

    /// `what` of so many, and the first of them.
    template <class Line>
    void list(const std::string& what, std::size_t count, const Line& line, std::size_t more = 0) {
        if (count == 0) {
            return;
        }
        out_ += what + " (" + std::to_string(count + more) + "):\n" +
                first_of(count, line, most_, more);
    }

    std::string line_of(const OpenImport& each) const {
        return "- " + place_of(snap_, each) + "  " + core::visible(each.code) + "\n";
    }

    static std::string line_of(const PathMention& each) {
        return "- " + each.path + (each.line == 0 ? "" : ":" + std::to_string(each.line)) + "  " +
               core::visible(each.code) + "\n";
    }

    void say(const std::string& text) { out_ += text; }

    std::string take() { return std::move(out_); }

private:
    const indexer::IndexSnapshot& snap_;
    std::size_t most_;
    std::string out_;
};

std::string written(const indexer::IndexSnapshot& snap, const edit::MovePlan& plan,
                    const std::vector<const OpenImport*>& open, std::size_t kept,
                    std::size_t most) {
    Notes out(snap, most);
    if (!open.empty()) {
        out.list("imports that would no longer lead where they do", open.size(),
                 [&](std::size_t i) { return out.line_of(*open[i]) + "  " + open[i]->why + "\n"; });
        out.say("fix: list the ones you edit yourself in keep (\"path:line\", or a file or "
                "directory for all in it), then the rest is written\n");
    }
    if (kept != 0) {
        out.say("kept as they are: " + std::to_string(kept) + "\n");
    }
    out.list("imports that nothing here can place, and that may be of it", plan.may_be.size(),
             [&](std::size_t i) { return out.line_of(plan.may_be[i]); });
    out.list("paths in what moves that lead elsewhere from the new place", plan.own.size(),
             [&](std::size_t i) { return Notes::line_of(plan.own[i]); });
    out.list("imports that led nowhere, and will lead to it", plan.ahead.size(),
             [&](std::size_t i) { return out.line_of(plan.ahead[i]); });
    out.list("not read, and may import it", plan.not_read.size(),
             [&](std::size_t i) { return Notes::line_of(plan.not_read[i]); });
    if (plan.unread != 0) {
        out.say(core::counted(plan.unread, "file") +
                " not read when the time was up, which may import it\n"
                "fix: ask again when the machine has less to do\n");
    }
    if (const auto pending = snap.status().pending; pending != 0) {
        out.say(core::counted(pending, "file") + " not indexed yet, which may import it\n"
                                                 "fix: settle, then ask again\n");
    }
    out.list(
        "written elsewhere, by no import, and not changed", plan.mentions.size(),
        [&](std::size_t i) { return Notes::line_of(plan.mentions[i]); }, plan.more_mentions);
    if (plan.unsearched != 0) {
        out.say("the search for such places stopped early: " +
                core::counted(plan.unsearched, "file") + " not searched\n");
    }
    if (plan.links_unread) {
        out.say("the search for symbolic links to it stopped early\n");
    }
    out.say(
        "not searched for it: ignored files, binary ones (UTF-16 is to git), files over 4 MiB, and "
        "kinds that ulsp does not read (.txt, .ini, justfile)\n");
    return out.take();
}

} // namespace

std::string place_of(const indexer::IndexSnapshot& snap, const OpenImport& each) {
    return snap.files()[each.file]->path + ":" + std::to_string(each.line);
}

std::string move_notes(const indexer::IndexSnapshot& snap, const edit::MovePlan& plan,
                       const std::vector<const OpenImport*>& open, std::size_t kept) {
    constexpr std::size_t long_enough = 14'000; // of the 24,000 characters of an answer
    constexpr std::size_t few = 8; // not `within`: an import that stops the move has two lines
    auto out = written(snap, plan, open, kept, most_listed);
    return out.size() <= long_enough ? out : written(snap, plan, open, kept, few);
}

std::size_t to_look_at(const edit::MovePlan& plan) {
    return plan.may_be.size() + plan.own.size() + plan.mentions.size() + plan.more_mentions +
           plan.not_read.size();
}

} // namespace ulsp::mcp::detail
