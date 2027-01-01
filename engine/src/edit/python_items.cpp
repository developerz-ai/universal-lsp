#include "edit/python_items.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace ulsp::edit::detail {
namespace {

using analysis::extract::Span;

constexpr std::string_view kBlanks = " \t";
constexpr auto kNone = std::string_view::npos;

/// Without the comma that parts two items, which is none of a comment, and the blanks behind it.
std::string without_comma(std::string_view between) {
    std::string out(between);
    std::size_t at = 0;
    while (at < out.size() && out[at] != ',') {
        at = out[at] == '#' ? std::min(out.find('\n', at), out.size()) : at + 1;
    }
    if (at < out.size()) {
        out.erase(at, std::min(out.find_first_not_of(kBlanks, at + 1), out.size()) - at);
    }
    return out;
}

/// `  # the desk` for the `,  # the desk` that ends a line.
std::string comment_of(std::string_view line) {
    line.remove_prefix(std::min(line.find('#'), line.size()));
    line = line.substr(0, line.find_last_not_of(" \t\r\n") + 1); // npos + 1 is 0
    return line.empty() ? std::string{} : "  " + std::string(line);
}

class Split {
public:
    Split(std::string_view text, Span range, const ImportStatement& statement,
          std::span<const TakenItem> to)
        : text_(text), range_(range), statement_(statement), items_(statement.items), to_(to),
          line_(text.rfind('\n', range.begin) + 1), // npos + 1 is 0
          indent_(between(line_, text.find_first_not_of(kBlanks, line_))),
          bracket_(text.substr(0, items_.front().whole.begin).find('(', statement.module.end)),
          alone_(is_alone()) {
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if (i == 0 || to[i].module != to[i - 1].module) {
                runs_.push_back({i, i, false});
            }
            runs_.back().last = i;
        }
        for (auto& run : runs_) {
            run.bare = is_bare(run);
        }
    }

    std::vector<TextEdit> edits() {
        put(statement_.module, to_.front().module);
        if (runs_.front().bare) {
            const bool parted = kBlanks.find(text_[bracket_ - 1]) != kNone; // not `import(till)`
            put({static_cast<std::uint32_t>(bracket_), items_.front().whole.begin},
                parted ? "" : " ");
        }
        for (std::size_t r = 0; r < runs_.size(); ++r) {
            const auto& run = runs_[r];
            if (r != 0) {
                put({items_[run.first - 1].whole.end, items_[run.first].whole.begin},
                    closed(runs_[r - 1]) + (alone_ ? line_break() + std::string(indent_) : "; ") +
                        "from " + to_[run.first].module + " import " + opened(run));
            }
            for (auto i = run.first; i <= run.last; ++i) {
                if (to_[i].moves) {
                    put(items_[i].whole, to_[i].said);
                }
            }
        }
        if (runs_.back().bare) {
            put({items_.back().whole.end, range_.end}, closed(runs_.back()));
        }
        if (runs_.size() > 1) {
            join();
        }
        return std::move(edits_);
    }

private:
    /// Items that one statement takes, the last one too.
    struct Run {
        std::size_t first;
        std::size_t last;
        bool bare; // it has no brackets, where the statement had some
    };

    /// What stands behind an item, up to the next or to the end of the statement. The rest of its
    /// line is of that item, and what is below that is of the next.
    struct Behind {
        std::string_view line; // with its break; empty: the next item is on it
        std::string_view rest;
    };

    std::string_view between(std::size_t begin, std::size_t end) const {
        return text_.substr(begin, end - begin);
    }

    Behind behind(std::size_t item) const {
        const auto all =
            between(items_[item].whole.end,
                    item + 1 < items_.size() ? items_[item + 1].whole.begin : range_.end);
        const auto line = all.substr(0, all.find('\n') + 1); // npos + 1 is 0
        return {line, all.substr(line.size())};
    }

    /// Whether the statement has its lines for itself, so that another one can stand below it.
    bool is_alone() const {
        const auto above = text_.substr(0, line_);
        const auto rest = between(range_.end, std::min(text_.find('\n', range_.end), text_.size()));
        const auto next = rest.find_first_not_of(" \t\r");
        return line_ + indent_.size() == range_.begin && !above.ends_with("\\\n") &&
               !above.ends_with("\\\r\n") && (next == kNone || rest[next] == '#');
    }

    /// What moves and is on one line, with no comment above or below it, is imported as it would be
    /// alone. What stays keeps its brackets.
    bool is_bare(const Run& run) const {
        const auto its = to_.subspan(run.first, run.last + 1 - run.first);
        if (bracket_ == kNone || !alone_ || its.size() == to_.size() ||
            !std::ranges::all_of(its, &TakenItem::moves)) {
            return false;
        }
        const auto above = run.first == 0 ? between(bracket_, items_.front().whole.begin)
                                          : behind(run.first - 1).rest;
        const auto below =
            run.last + 1 == items_.size() ? behind(run.last).rest : std::string_view{};
        return between(items_[run.first].whole.begin, items_[run.last].whole.end).find('\n') ==
                   kNone &&
               above.find('#') == kNone && below.find('#') == kNone;
    }

    /// How the statement of `run` ends, behind its last item.
    std::string closed(const Run& run) const {
        const auto line = behind(run.last).line;
        if (bracket_ == kNone) {
            return {};
        }
        if (run.bare) {
            return comment_of(line);
        }
        return line.empty() ? ")" : std::string(line) + std::string(indent_) + ")";
    }

    /// What stands before the first item of `run` in a statement of its own.
    std::string opened(const Run& run) const {
        if (bracket_ == kNone || run.bare) {
            return {};
        }
        const auto [line, rest] = behind(run.first - 1);
        if (line.empty()) {
            return "(";
        }
        const bool parted = without_comma(line).size() != line.size();
        return "(" + line_break() + (parted ? std::string(rest) : without_comma(rest));
    }

    std::string line_break() const {
        const auto end = text_.find('\n');
        return end != kNone && end != 0 && text_[end - 1] == '\r' ? "\r\n" : "\n";
    }

    void put(Span at, std::string with) {
        if (between(at.begin, at.end) != with) {
            edits_.push_back({at.begin, at.end, std::move(with)});
        }
    }

    /// Makes one edit of all.
    void join() {
        TextEdit one{edits_.front().begin, edits_.back().end, {}};
        std::size_t at = one.begin;
        for (const auto& each : edits_) {
            one.text.append(between(at, each.begin)).append(each.text);
            at = each.end;
        }
        edits_.clear();
        edits_.push_back(std::move(one));
    }

    std::string_view text_;
    Span range_;
    const ImportStatement& statement_;
    const std::vector<ImportItem>& items_;
    std::span<const TakenItem> to_;
    std::size_t line_; // where the one that the statement begins on begins
    std::string_view indent_;
    std::size_t bracket_; // npos: there is none
    bool alone_;
    std::vector<Run> runs_;
    std::vector<TextEdit> edits_;
};

} // namespace

std::vector<TextEdit> take_items(std::string_view text, Span range,
                                 const ImportStatement& statement, std::span<const TakenItem> to) {
    return Split(text, range, statement, to).edits();
}

} // namespace ulsp::edit::detail
