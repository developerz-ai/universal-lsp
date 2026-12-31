#include "index/file_answers.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/prose.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/search/query_parse.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/workspace/defaults.hpp"
#include "index/asked_words.hpp"
#include "index/explore_terms.hpp"
#include "index/innermost_rows.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <set>
#include <system_error>
#include <unordered_map>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::search::split_identifier;
using analysis::search::stem;

constexpr std::size_t most_read = std::size_t{2} << 20;

void add(std::vector<std::string>& to, std::string what) {
    if (!what.empty() && std::ranges::find(to, what) == to.end()) {
        to.push_back(std::move(what));
    }
}

void add_stems(std::vector<std::string>& to, std::string_view text) {
    for (const auto& word : split_identifier(text)) {
        if (word.size() > 1 && !is_filler(word)) {
            add(to, stem(word));
        }
    }
}

/// `tokio-rt-worker`, `callHierarchy/incomingCalls`, `app.timeout`: no word of a sentence.
bool joined_by_a_mark(std::string_view token) {
    const auto mark = token.find_first_of("-_/.:$@#");
    return mark != std::string_view::npos && mark != 0 && mark + 1 < token.size();
}

/// What a definition is in the answer: a local, and what is in one, is told of as the function it
/// is in; a namespace, which holds a whole file, is nobody's answer.
Row told_as(const analysis::index::SymbolTable& t, Row row) {
    constexpr Row none = analysis::index::SymbolTable::kNoRow;
    const auto holds_a_value = [&](Row r) {
        const auto kind = t.kind[r];
        return kind == NodeKind::constant || kind == NodeKind::variable ||
               kind == NodeKind::field || kind == NodeKind::type || kind == NodeKind::enum_member;
    };
    for (Row at = row; at != none && holds_a_value(at); at = t.parent[at]) {
        if (const Row holder = t.parent[at];
            holder != none && analysis::graph::callable(t.kind[holder])) {
            return holder;
        }
    }
    return row == none || t.kind[row] == NodeKind::module ? kNoIndex : row;
}

/// What the line `code`, at `begin` of its file without its blanks, is to a definition under it.
enum class Over : std::uint8_t {
    comment,
    attribute, // `@app.route(`, `#[inline]`: with what follows it down to the definition
    code,      // a statement of its own
};

Over over(std::string_view code, std::uint32_t begin, const analysis::extract::ProseMap& prose) {
    using analysis::extract::name_byte;
    const auto word =
        static_cast<std::uint32_t>(std::ranges::find_if(code, name_byte) - code.begin());
    const auto rest = code.substr(word);
    const auto size =
        static_cast<std::uint32_t>(std::ranges::find_if_not(rest, name_byte) - rest.begin());
    const auto kind = prose.at(begin + word, begin + word + size);
    // A guest's comments, those of a page's script, are not among the prose.
    const bool opens = code.starts_with("//") || code.starts_with("/*") || code.starts_with('*');
    if (!prose.known() || kind == analysis::extract::ProseKind::comment || (!kind && opens)) {
        return Over::comment;
    }
    const bool mark = code.starts_with('@') || code.starts_with("#[") || code.starts_with('[') ||
                      code.starts_with('-'); // `-spec` of Erlang
    return mark ? Over::attribute : Over::code;
}

} // namespace

/// A file as it was indexed, line by line.
struct FileAnswers::Text {
    std::uint32_t file = 0;
    core::MappedFile held;
    std::vector<std::uint32_t> starts; // of each line
    std::vector<Row> whose;            // by line; kNoIndex: no definition's
    std::vector<bool> above;           // the line is a comment or an attribute over it

    std::string_view line(std::size_t at) const {
        const auto end = at + 1 < starts.size() ? starts[at + 1] : held.view().size();
        return held.view().substr(starts[at], end - starts[at]);
    }

    std::size_t line_at(std::uint32_t byte) const {
        return static_cast<std::size_t>(std::ranges::upper_bound(starts, byte) - starts.begin()) -
               1;
    }
};

AskedText asked_text(std::string_view query, std::span<const std::string> called, bool question) {
    constexpr std::size_t longest_phrase = 200;
    AskedText out;
    out.question = question;
    for (const char quote : {'"', '`'}) {
        for (auto from = query.find(quote); from != std::string_view::npos;) {
            const auto to = query.find(quote, from + 1);
            if (to == std::string_view::npos) {
                break;
            }
            const auto phrase = query.substr(from + 1, to - from - 1);
            if (phrase.find(' ') != std::string_view::npos && phrase.size() <= longest_phrase) {
                add(out.exact, std::string(phrase));
            }
            from = query.find(quote, to + 1);
        }
    }
    constexpr std::string_view spaces = " \t\r\n";
    constexpr std::string_view around = "\"'`.,;:!?()[]{}<>";
    while (!query.empty()) {
        auto token = query.substr(0, query.find_first_of(spaces));
        query.remove_prefix(std::min(token.size() + 1, query.size()));
        while (token.starts_with("./")) {
            token.remove_prefix(2);
        }
        const auto begin = token.find_first_not_of(around);
        if (begin == std::string_view::npos) {
            continue;
        }
        token = token.substr(begin, token.find_last_not_of(around) - begin + 1);
        if (const auto path = path_part(token);
            std::ranges::find(called, path) != called.end()) { // `a.py:open` asks for `open`
            token.remove_prefix(std::min(path.size() + 1, token.size()));
            token = token.find_first_not_of("0123456789:-") == std::string_view::npos
                        ? std::string_view{}
                        : token;
        }
        if (token.size() < 2 || is_filler(token)) {
            continue;
        }
        if (!question || written_as_code(token) || joined_by_a_mark(token)) {
            add(out.exact, std::string(token));
        } else {
            add_stems(out.words, token);
        }
    }
    return out;
}

FileAnswers::FileAnswers(const IndexSnapshot& snap, const std::filesystem::path& root,
                         std::span<const std::uint32_t> files, AskedText asked)
    : asked_(std::move(asked)), first_(asked_.exact.size()) {
    const auto texts = read(snap, root, files);
    std::set<Row> definitions;
    for (const Text& text : texts) {
        definitions.insert(text.whose.begin(), text.whose.end());
    }
    definitions.erase(kNoIndex);
    find_exact(texts);
    for (std::size_t w = 0; asked_.question && w < asked_.exact.size(); ++w) {
        if (!first_[w]) {
            add_stems(asked_.words, asked_.exact[w]);
        }
    }
    find_words(texts);
    weigh(snap, definitions.size());
}

namespace {

/// The definition that begins first on each line of `file`, and where: `clerk` of the line
/// `export default function clerk() {`, whose range begins at `function`.
struct FirstOnLine {
    struct Def {
        Row row = analysis::index::SymbolTable::kNoRow;
        std::uint32_t begin = 0;
    };

    std::vector<Def> of;

    FirstOnLine(const IndexSnapshot& snap, std::uint32_t file, std::size_t lines) : of(lines) {
        const auto& ranges = snap.files()[file]->extracted->surface().defs.range;
        for (const Row row : snap.rows_of_file(file)) {
            const auto line = snap.symbols().start_line[row];
            const auto begin = ranges[snap.row_def(row)].bytes.begin;
            if (line < lines &&
                (of[line].row == analysis::index::SymbolTable::kNoRow || begin < of[line].begin)) {
                of[line] = {row, begin};
            }
        }
    }

    /// The one of `line`, if from `begin` to it there are but words: `export`, `const`.
    Row behind_words(std::string_view text, std::size_t line, std::uint32_t begin) const {
        const Def& def = of[line];
        return def.row != analysis::index::SymbolTable::kNoRow && begin < def.begin &&
                       def.begin <= text.size() &&
                       std::ranges::all_of(
                           text.substr(begin, def.begin - begin),
                           [](char c) { return c == ' ' || analysis::extract::name_byte(c); })
                   ? def.row
                   : analysis::index::SymbolTable::kNoRow;
    }
};

} // namespace

std::vector<FileAnswers::Text> FileAnswers::read(const IndexSnapshot& snap,
                                                 const std::filesystem::path& root,
                                                 std::span<const std::uint32_t> files) {
    const auto& t = snap.symbols();
    std::vector<Text> out;
    std::size_t bytes = 0;
    for (const auto file : files) {
        const auto& record = *snap.files()[file];
        const auto path = core::path_from_utf8(record.path);
        // Asked before it is read: a log that somebody writes to may be gigabytes by now, and no
        // file of the index is.
        std::error_code ec;
        const auto size = std::filesystem::file_size(root / path, ec);
        if (ec || size > workspace::max_index_bytes) {
            unsearched_.push_back({.file = file, .changed = true});
            continue;
        }
        if (!out.empty() && bytes + size > most_read) {
            unsearched_.push_back({.file = file, .changed = false});
            continue;
        }
        auto held = core::MappedFile::open_beneath(root, path);
        if (!held || core::hash128(held.value().view()) != record.content) {
            unsearched_.push_back({.file = file, .changed = true});
            continue;
        }
        Text text{file, std::move(held.value()), {0}, {}, {}};
        const auto view = text.held.view();
        bytes += view.size();
        for (auto at = view.find('\n'); at != view.npos && at + 1 < view.size();
             at = view.find('\n', at + 1)) {
            text.starts.push_back(static_cast<std::uint32_t>(at + 1));
        }
        const InnermostRows innermost(snap, file);
        const auto prose = record.extracted->prose();
        const std::size_t lines = text.starts.size();
        const FirstOnLine first(snap, file, lines);
        text.whose.assign(lines, kNoIndex);
        text.above.assign(lines, false);
        // From the end: a comment is of the definition that begins under it. A statement between
        // the two is not, and does not part them: C++'s `template <class T>`.
        Row under = kNoIndex;
        std::size_t told = lines; // from here on it is known whose the lines over `under` are
        for (std::size_t line = lines; line-- > 0;) {
            const auto code = text.line(line).find_first_not_of(" \t\r\n");
            if (code == std::string_view::npos) {
                under = kNoIndex;
                continue;
            }
            const auto begin = text.starts[line] + static_cast<std::uint32_t>(code);
            auto row = first.behind_words(view, line, begin);
            if (row == analysis::index::SymbolTable::kNoRow) {
                row = innermost.at(begin).value_or(analysis::index::SymbolTable::kNoRow);
            }
            const Row whose = told_as(t, row);
            text.whose[line] = whose;
            if (whose != kNoIndex && t.start_line[whose] == line) {
                under = whose;
                told = line;
            } else if (under == kNoIndex || whose != told_as(t, t.parent[under])) {
                under = kNoIndex;
            } else if (const auto what = over(text.line(line).substr(code), begin, prose);
                       what != Over::code) {
                const auto end = what == Over::attribute ? told : line + 1;
                std::fill(text.whose.begin() + static_cast<std::ptrdiff_t>(line),
                          text.whose.begin() + static_cast<std::ptrdiff_t>(end), under);
                std::fill(text.above.begin() + static_cast<std::ptrdiff_t>(line),
                          text.above.begin() + static_cast<std::ptrdiff_t>(end), true);
                told = line;
            }
        }
        out.push_back(std::move(text));
    }
    return out;
}

void FileAnswers::find_exact(std::span<const Text> texts) {
    const std::vector<std::string_view> names(asked_.exact.begin(), asked_.exact.end());
    if (names.empty()) {
        return;
    }
    const AskedWords asked(names);
    for (const Text& text : texts) {
        static_cast<void>(asked.in(text.held.view(), [&](std::size_t word, std::uint32_t begin) {
            const auto line = text.line_at(begin);
            const auto number = static_cast<std::uint32_t>(line + 1);
            if (auto& first = first_[word];
                !first || (first->file == text.file && number < first->line)) {
                first = Place{text.file, number};
            }
            if (text.whose[line] != kNoIndex) {
                hits_.push_back({text.whose[line], number, word, text.above[line]});
            }
        }));
    }
}

void FileAnswers::find_words(std::span<const Text> texts) {
    said_.assign(asked_.words.size(), std::nullopt);
    std::unordered_map<std::string_view, std::size_t> asked;
    for (std::size_t w = 0; w < asked_.words.size(); ++w) {
        asked.emplace(asked_.words[w], asked_.exact.size() + w);
    }
    if (asked.empty()) {
        return;
    }
    // A text has each of its names many times.
    std::unordered_map<std::string_view, std::vector<std::size_t>> known;
    const auto words_in = [&](std::string_view name) -> const std::vector<std::size_t>& {
        const auto [at, first] = known.try_emplace(name);
        if (first) {
            for (const auto& word : split_identifier(name)) {
                if (const auto found = asked.find(stem(word)); found != asked.end()) {
                    at->second.push_back(found->second);
                }
            }
        }
        return at->second;
    };
    using analysis::extract::name_byte;
    for (const Text& text : texts) {
        for (std::size_t line = 0; line < text.starts.size(); ++line) {
            const auto code = text.line(line);
            for (std::size_t i = 0; i < code.size(); ++i) {
                const std::size_t begin = i;
                while (i < code.size() && name_byte(code[i])) {
                    ++i;
                }
                if (i == begin) {
                    continue;
                }
                for (const auto word : words_in(code.substr(begin, i - begin))) {
                    if (auto& said = said_[word - asked_.exact.size()]; !said) {
                        said = Place{text.file, static_cast<std::uint32_t>(line + 1)};
                    }
                    if (text.whose[line] != kNoIndex) {
                        hits_.push_back({text.whose[line], static_cast<std::uint32_t>(line + 1),
                                         word, text.above[line]});
                    }
                }
            }
        }
    }
}

void FileAnswers::weigh(const IndexSnapshot& snap, std::size_t definitions) {
    std::ranges::sort(hits_);
    hits_.erase(std::ranges::unique(hits_).begin(), hits_.end());
    const std::size_t exact = asked_.exact.size();
    // Of each word: which definitions have it, and of those the ones that have it in their code.
    std::vector<std::set<Row>> have(exact + asked_.words.size());
    std::vector<std::set<Row>> in_code(have.size());
    for (const Hit& hit : hits_) {
        have[hit.word].insert(hit.row);
        if (!hit.above) {
            in_code[hit.word].insert(hit.row);
        }
    }
    std::vector<double> weight(have.size(), 0);
    for (std::size_t w = 0; w < have.size(); ++w) {
        if (!have[w].empty()) {
            weight[w] = std::log(1.0 + static_cast<double>(definitions) /
                                           static_cast<double>(have[w].size()));
        }
    }
    const auto worth = [&](std::size_t word, bool above) { // a name as typed counts for two words
        return weight[word] * (word < exact && !above ? 2.0 : 1.0);
    };
    for (const Hit& hit : hits_) {
        told_[hit.row].lines[hit.line] += worth(hit.word, hit.above);
    }
    for (std::size_t w = 0; w < have.size(); ++w) {
        for (const Row row : have[w]) {
            told_[row].score += worth(w, !in_code[w].contains(row));
        }
    }
    const auto& t = snap.symbols();
    for (auto& [row, told] : told_) {
        // Words beside each other say one thing.
        double best = 0;
        for (const auto& [line, own] : told.lines) {
            const auto beside = [&](std::uint32_t other) {
                const auto at = told.lines.find(other);
                return at == told.lines.end() ? 0.0 : at->second / 2;
            };
            best = std::max(best, own + beside(line - 1) + beside(line + 1));
        }
        told.score += best;
        for (const auto& word : split_identifier(t.name(row))) {
            const auto named = std::ranges::find(asked_.words, stem(word));
            told.score +=
                named == asked_.words.end()
                    ? 0
                    : weight[exact + static_cast<std::size_t>(named - asked_.words.begin())];
        }
        // A long function has every word somewhere.
        constexpr double lines_of_one = 20;
        const double lines = t.end_line[row] - t.start_line[row] + 1;
        told.score /= 1 + 0.1 * std::log2(1 + lines / lines_of_one);
    }
}

std::vector<FileAnswers::Answer> FileAnswers::best(std::size_t most) const {
    std::vector<Answer> out;
    out.reserve(told_.size());
    for (const auto& [row, told] : told_) {
        out.push_back({row, told.score});
    }
    std::ranges::stable_sort(out, std::ranges::greater{}, &Answer::share);
    const double top = out.empty() ? 1 : out.front().share;
    for (Answer& answer : out) {
        answer.share /= top;
    }
    const auto end = std::ranges::find_if(out, [](const Answer& a) { return a.share < 0.5; });
    out.erase(end, out.end());
    if (out.size() > most) {
        out.resize(most);
    }
    return out;
}

std::vector<std::uint32_t> FileAnswers::lines_of(Row row) const {
    constexpr std::size_t most = 3;
    const auto told = told_.find(row);
    if (told == told_.end()) {
        return {};
    }
    std::vector<std::pair<double, std::uint32_t>> lines;
    lines.reserve(told->second.lines.size());
    for (const auto& [line, worth] : told->second.lines) {
        lines.emplace_back(-worth, line);
    }
    std::ranges::sort(lines);
    std::vector<std::uint32_t> out;
    for (const auto& [worth, line] : lines | std::views::take(most)) {
        out.push_back(line);
    }
    std::ranges::sort(out);
    return out;
}

std::optional<FileAnswers::Place> FileAnswers::first(std::string_view word) const {
    const auto at = std::ranges::find(asked_.exact, word);
    return at == asked_.exact.end() ? std::nullopt
                                    : first_[static_cast<std::size_t>(at - asked_.exact.begin())];
}

std::optional<FileAnswers::Place> FileAnswers::said_at(std::string_view word) const {
    if (const auto typed = first(word)) {
        return typed;
    }
    std::optional<Place> out;
    for (const std::string& part : split_identifier(word)) {
        const auto at = std::ranges::find(asked_.words, stem(part));
        const auto said = at == asked_.words.end()
                              ? std::nullopt
                              : said_[static_cast<std::size_t>(at - asked_.words.begin())];
        if (!said) {
            return std::nullopt;
        }
        out = out ? out : said;
    }
    return out;
}

} // namespace ulsp::indexer
