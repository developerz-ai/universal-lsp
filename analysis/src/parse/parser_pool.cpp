#include "analysis/parse/parser_pool.hpp"

#include "analysis/parse/prefix_macros.hpp"
#include "analysis/parse/time_limit.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>

namespace ulsp::analysis::parse {
namespace {

struct ThreadState {
    ParserHandle parser{ts_parser_new()};
    QueryCursorHandle cursor{ts_query_cursor_new()};
    std::uint32_t cursor_limit = 0; // the highest match limit `cursor` has run with
    /// A halted parse left resumable state behind. Reset lazily, at the next
    /// parse: freeing a 10 MB partial parse costs milliseconds the cancelled
    /// job must not spend before it reports back.
    bool needs_reset = false;
};

ThreadState& thread_state() {
    thread_local ThreadState state;
    return state;
}

bool stop_requested(TSParseState* state) {
    return static_cast<const std::stop_token*>(state->payload)->stop_requested() ||
           TimeLimit::reached();
}

} // namespace

core::Result<TreeHandle> parse(const ParseRequest& request, const std::stop_token& stop) {
    if (request.language == nullptr) {
        throw core::InvariantError("parse::parse", "null TSLanguage",
                                   "resolve the language through LanguageRegistry first");
    }
    if (request.bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw core::InvariantError("parse::parse",
                                   "text of " + std::to_string(request.bytes.size()) +
                                       " bytes exceeds tree-sitter's 4 GiB offsets",
                                   "route the file through skip_policy before parsing");
    }
    // tree-sitter polls the callback every ~100 operations; a small input can
    // finish before the first poll, so an already-stopped job stops here.
    if (stop.stop_requested() || TimeLimit::reached()) {
        return core::fail(core::Cancelled("parse::parse", "stop requested before parse",
                                          "none: the job was superseded or cancelled"));
    }
    ThreadState& state = thread_state();
    TSParser* parser = state.parser.get();
    if (state.needs_reset) {
        ts_parser_reset(parser);
        state.needs_reset = false;
    }
    if (!ts_parser_set_language(parser, request.language)) {
        throw core::InvariantError(
            "parse::parse",
            "grammar ABI " + std::to_string(ts_language_abi_version(request.language)) +
                " is not accepted by the tree-sitter runtime",
            "regenerate the grammar's parser.c against the vendored runtime");
    }
    const auto ranges_ok = ts_parser_set_included_ranges(
        parser, request.included_ranges.empty() ? nullptr : request.included_ranges.data(),
        static_cast<std::uint32_t>(request.included_ranges.size()));
    if (!ranges_ok) {
        throw core::InvariantError("parse::parse", "included ranges overlap or are unordered",
                                   "sort injection ranges by start and merge overlaps");
    }

    // Local copies: the C payloads are non-const pointers.
    std::stop_token token = stop;
    std::string_view text = request.bytes;
    std::string blanked;
    if (has_prefix_macros(request.language)) {
        if (const auto macros = prefix_macros(text); !macros.empty()) {
            blanked = text;
            for (const auto at : macros) {
                if (at.kind == MacroSpan::Kind::enum_macro) {
                    // `typedef NS_ENUM(NSInteger, State) { ... }` has no `enum` the grammar
                    // can read. Give it one in place, keep the name at its own bytes, and
                    // blank the rest: every offset of the declaration stays the same.
                    std::fill(blanked.begin() + at.begin, blanked.begin() + at.end, ' ');
                    // `enum` ends where the name argument began, then the name itself
                    // is copied back at its own bytes.
                    const auto keyword =
                        at.name_begin - at.begin >= 4 ? 4U : at.name_begin - at.begin;
                    blanked.replace(at.begin, keyword, "enum", 0, keyword);
                    for (auto i = at.name_begin; i < at.name_end; ++i) {
                        blanked[i] = text[i];
                    }
                    continue;
                }
                std::replace_if(
                    blanked.begin() + at.begin, blanked.begin() + at.end,
                    [](char c) { return c != '\n'; }, ' '); // a call may take several lines
            }
            text = blanked;
        }
    }

    TSParseOptions options{};
    options.payload = &token;
    options.progress_callback = &stop_requested;

    TSInput input{};
    input.payload = &text;
    input.read = [](void* payload, std::uint32_t byte, TSPoint,
                    std::uint32_t* read) -> const char* {
        const auto& source = *static_cast<const std::string_view*>(payload);
        if (byte >= source.size()) {
            *read = 0;
            return "";
        }
        *read = static_cast<std::uint32_t>(source.size() - byte);
        return source.data() + byte;
    };
    input.encoding = TSInputEncodingUTF8;

    TreeHandle tree{ts_parser_parse_with_options(parser, request.old_tree, input, options)};
    if (tree == nullptr) {
        // A halted parse keeps its state for resumption; this job will not
        // resume, and the next parse must not either.
        state.needs_reset = true;
        return core::fail(core::Cancelled("parse::parse", "stop requested during parse",
                                          "none: the job was superseded or cancelled"));
    }
    return tree;
}

TSQueryCursor* thread_query_cursor(std::uint32_t match_limit) {
    auto& state = thread_state();
    if (match_limit < state.cursor_limit) {
        // A cursor reuses the capture lists earlier runs allocated without
        // checking the limit: after a higher one, this one would not hold, and
        // whether a file is `partial` would depend on the files before it.
        state.cursor.reset(ts_query_cursor_new());
    }
    state.cursor_limit = match_limit;
    ts_query_cursor_set_match_limit(state.cursor.get(), match_limit);
    return state.cursor.get();
}

} // namespace ulsp::analysis::parse
