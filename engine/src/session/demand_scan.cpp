#include "session/demand_scan.hpp"

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <exception>
#include <memory_resource>
#include <numeric>
#include <string_view>

namespace ulsp::session::detail {
namespace {

using analysis::extract::DefKind;
using core::MappedFile;

constexpr std::size_t npos = std::string_view::npos;
constexpr std::size_t scan_batch = 256;
constexpr std::size_t judge_batch = 8;
/// Lines of one file that are judged for one token.
constexpr std::size_t max_lines_of_file = 32;
/// A line with more than this before the name, or after it, was not written by hand.
constexpr std::size_t max_reach = 400;

bool ident_char(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$';
}

bool blank(char c) noexcept {
    return c == ' ' || c == '\t';
}

/// Runs `work(i)` for each i below `n` on the pool, until the scan is stopped. None of it runs
/// any more when this returns, or throws what one of them threw.
template <class F>
void each(const Scan& scan, std::size_t n, std::size_t batch, const F& work) {
    std::vector<core::TaskHandle> handles;
    for (std::size_t begin = 0; begin < n; begin += batch) {
        const std::size_t end = std::min(n, begin + batch);
        handles.push_back(
            scan.pool.submit(end - begin, [&, begin, end](const std::stop_token& own) {
                for (std::size_t i = begin;
                     i < end && !own.stop_requested() && !scan.stop.stop_requested(); ++i) {
                    work(i);
                }
            }));
    }
    std::exception_ptr failed;
    for (const auto& handle : handles) {
        try {
            handle.wait();
        } catch (...) {
            failed = std::current_exception();
        }
    }
    if (failed) {
        std::rethrow_exception(failed);
    }
}

std::optional<MappedFile> open(const Scan& scan, const std::string& path) {
    auto file =
        MappedFile::open_beneath(scan.root, core::path_from_utf8(path),
                                 std::pmr::new_delete_resource(), scan.limits.max_scan_file_bytes);
    return file ? std::optional(std::move(file).value()) : std::nullopt;
}

/// Where `word` is next in `text`, from `from` on, and no part of a longer one.
std::size_t find_word(std::string_view text, std::string_view word, std::size_t from) {
    for (auto at = text.find(word, from); at != npos; at = text.find(word, at + word.size())) {
        const std::size_t end = at + word.size();
        if ((at == 0 || !ident_char(text[at - 1])) &&
            (end == text.size() || !ident_char(text[end]))) {
            return at;
        }
    }
    return npos;
}

/// Whether a definition can have a name between `before`, its line so far, and `after`:
/// `class Name`, `def self.name`, `Row *name(`, Go's `func (r *Row) name`, `NAME = 1`. Cheap,
/// and wrong only in one way: it lets some uses pass.
bool may_define(std::string_view before, std::string_view after) {
    const auto next = after.find_first_not_of(" \t");
    if (next != npos && std::string_view(",;.)}]>*&\"'`").find(after[next]) != npos) {
        return false;
    }
    const auto drop = [&](auto&& is) {
        const std::string_view all = before;
        while (!before.empty() && is(before.back())) {
            before.remove_suffix(1);
        }
        return all.substr(before.size());
    };
    bool qualified = false;
    while (!drop([](char c) { return c == '.' || c == ':'; }).empty()) {
        qualified = true;
        drop(ident_char);
    }
    if (before.empty()) {
        return !qualified; // `models.Name(…)` is a use
    }
    if (drop([](char c) { return blank(c) || c == '*' || c == '&'; }).empty()) {
        return false;
    }
    const std::string_view word = drop(ident_char);
    if (word.empty()) {
        return !before.empty() && std::string_view(")>]").find(before.back()) != npos;
    }
    // Most uses stand behind one of these and no definition does, which a line alone may not
    // tell: to Dart `return name();` declares a function that gives a `return`.
    constexpr std::array<std::string_view, 5> uses{"await", "import", "new", "return", "throw"};
    return std::ranges::find(uses, word) == uses.end();
}

/// `line` and what closes the brackets it leaves open: `class Name {` is read as a class only
/// when it ends.
std::string closed(std::string_view line) {
    std::string open;
    for (const char c : line) {
        if (c == '(' || c == '[' || c == '{') {
            open += c == '(' ? ')' : c == '[' ? ']' : '}';
        } else if (!open.empty() && c == open.back()) {
            open.pop_back();
        }
    }
    return std::string(line) + std::string(open.rbegin(), open.rend()) + "\n";
}

/// Whether `line` alone, which has `name`, is a definition of that name in `language`. An
/// `indented` variable or constant is a local, most likely.
bool defines(const analysis::parse::Language& language, std::string_view line,
             std::string_view name, bool indented, const std::stop_token& stop) {
    const core::ArenaScope scope;
    analysis::extract::ExtractContext context;
    context.stop = stop;
    context.scratch = scope.resource();
    const auto facts = analysis::extract::extract_file_facts(language, closed(line), context);
    if (!facts) {
        return false; // stopped
    }
    const auto& defs = facts.value().defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const bool local =
            indented && (defs.kind[d] == DefKind::variable || defs.kind[d] == DefKind::constant);
        const std::string_view defined = facts.value().str(defs.name[d]);
        const std::size_t outer = defined.size() - std::min(defined.size(), name.size());
        if (!local && defined.ends_with(name) && (outer == 0 || !ident_char(defined[outer - 1]))) {
            return true; // Elixir calls a module by all of `App.Name`
        }
    }
    return false;
}

/// Whether a line of the file at `path` defines `token`. Counts what it judges in `judged`.
bool has_definition(const Scan& scan, const std::string& path, std::string_view token,
                    std::atomic<std::size_t>& judged) {
    const auto file = open(scan, path);
    if (!file) {
        return false;
    }
    const std::string_view text = file->view();
    const auto* language = scan.languages.detect(path, text);
    if (language == nullptr) {
        return false;
    }
    std::size_t here = 0;
    for (auto at = find_word(text, token, 0); at != npos;
         at = find_word(text, token, at + token.size())) {
        std::string_view before =
            text.substr(at - std::min(at, max_reach), std::min(at, max_reach));
        const auto start = before.rfind('\n');
        if (start == npos && at > max_reach) {
            continue;
        }
        before.remove_prefix(start == npos ? 0 : start + 1);
        const std::size_t indent = std::min(before.find_first_not_of(" \t"), before.size());
        before.remove_prefix(indent);
        std::string_view after = text.substr(at + token.size(), max_reach);
        after = after.substr(0, after.find_first_of("\r\n"));
        if (!may_define(before, after)) {
            continue;
        }
        if (++here > max_lines_of_file || judged.fetch_add(1) >= scan.limits.max_judged_lines ||
            scan.stop.stop_requested()) {
            return false;
        }
        const std::string_view line(before.data(), before.size() + token.size() + after.size());
        if (defines(*language, line, token, indent != 0, scan.stop)) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<Evidence> look_for_words(const Scan& scan) {
    std::vector<Evidence> found(scan.paths.size());
    each(scan, found.size(), scan_batch, [&](std::size_t i) {
        const auto file = open(scan, scan.paths[i]);
        if (!file) {
            return;
        }
        const std::string_view text = file->view();
        for (std::size_t t = 0; t < std::min(scan.tokens.size(), Scan::max_tokens); ++t) {
            const std::uint64_t bit = std::uint64_t{1} << t;
            const auto at = text.find(scan.tokens[t]);
            found[i].parts |= at != npos ? bit : 0;
            found[i].words |= at != npos && find_word(text, scan.tokens[t], at) != npos ? bit : 0;
        }
    });
    return found;
}

void look_for_definitions(const Scan& scan, std::span<Evidence> evidence) {
    std::vector<std::vector<std::size_t>> having(std::min(scan.tokens.size(), Scan::max_tokens));
    for (std::size_t i = 0; i < evidence.size(); ++i) {
        for (std::size_t t = 0; t < having.size(); ++t) {
            if ((evidence[i].words >> t & 1U) != 0) {
                having[t].push_back(i);
            }
        }
    }
    std::vector<std::size_t> rarest_first(having.size());
    std::iota(rarest_first.begin(), rarest_first.end(), 0);
    std::ranges::stable_sort(rarest_first, {}, [&](std::size_t t) { return having[t].size(); });
    std::atomic<std::size_t> judged{0};
    for (const std::size_t t : rarest_first) {
        each(scan, having[t].size(), judge_batch, [&](std::size_t n) {
            const std::size_t i = having[t][n]; // each file by one task: no two write one element
            if (judged.load() < scan.limits.max_judged_lines &&
                has_definition(scan, scan.paths[i], scan.tokens[t], judged)) {
                evidence[i].defined |= std::uint64_t{1} << t;
            }
        });
    }
}

} // namespace ulsp::session::detail
