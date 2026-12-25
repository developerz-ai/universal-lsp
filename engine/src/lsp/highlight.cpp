// highlights.scm -> one style per byte: the capture-to-style table, the paint
// rule, and the injected languages laid over their host.
#include "engine/lsp/highlight.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <utility>

namespace ulsp::lsp {
namespace {

namespace parse = analysis::parse;

constexpr std::array<std::string_view, 24> token_types{
    "namespace",     "type",      "class",    "enum",     "interface",  "struct",
    "typeParameter", "parameter", "variable", "property", "enumMember", "event",
    "function",      "method",    "macro",    "keyword",  "modifier",   "comment",
    "string",        "number",    "regexp",   "operator", "decorator",  "label"};

constexpr std::array<std::string_view, 10> token_modifiers{
    "declaration", "definition", "readonly",     "static",        "deprecated",
    "abstract",    "async",      "modification", "documentation", "defaultLibrary"};

constexpr std::uint32_t type_index(std::string_view name) {
    for (std::uint32_t i = 0; i < token_types.size(); ++i) {
        if (token_types[i] == name) {
            return i;
        }
    }
    return 0;
}

constexpr std::uint32_t readonly = 1U << 2U;
constexpr std::uint32_t documentation = 1U << 8U;
constexpr std::uint32_t default_library = 1U << 9U;

/// Capture prefix -> style; the longest prefix of a capture name wins.
struct Rule {
    std::string_view prefix;
    std::optional<HighlightStyle> style; // nullopt: plain text, whatever is around it
};

const std::array<Rule, 40> rules{{
    {"comment", HighlightStyle{type_index("comment"), 0}},
    {"comment.documentation", HighlightStyle{type_index("comment"), documentation}},
    {"string", HighlightStyle{type_index("string"), 0}},
    {"string.special.regex", HighlightStyle{type_index("regexp"), 0}},
    {"string.special.symbol", HighlightStyle{type_index("enumMember"), 0}},
    {"string.special.key", HighlightStyle{type_index("property"), 0}},
    {"escape", HighlightStyle{type_index("string"), 0}},
    {"text.literal", HighlightStyle{type_index("string"), 0}},
    {"text.uri", HighlightStyle{type_index("string"), 0}},
    {"text.title", HighlightStyle{type_index("keyword"), 0}},
    {"text.reference", HighlightStyle{type_index("variable"), 0}},
    {"number", HighlightStyle{type_index("number"), 0}},
    {"boolean", HighlightStyle{type_index("keyword"), 0}},
    {"constant", HighlightStyle{type_index("variable"), readonly}},
    {"constant.builtin", HighlightStyle{type_index("variable"), readonly | default_library}},
    {"keyword", HighlightStyle{type_index("keyword"), 0}},
    {"conditional", HighlightStyle{type_index("keyword"), 0}},
    {"repeat", HighlightStyle{type_index("keyword"), 0}},
    {"preproc", HighlightStyle{type_index("macro"), 0}},
    {"operator", HighlightStyle{type_index("operator"), 0}},
    {"function", HighlightStyle{type_index("function"), 0}},
    {"function.builtin", HighlightStyle{type_index("function"), default_library}},
    {"function.method", HighlightStyle{type_index("method"), 0}},
    {"function.method.builtin", HighlightStyle{type_index("method"), default_library}},
    {"function.macro", HighlightStyle{type_index("macro"), 0}},
    {"method", HighlightStyle{type_index("method"), 0}},
    {"constructor", HighlightStyle{type_index("class"), 0}},
    {"type", HighlightStyle{type_index("type"), 0}},
    {"type.builtin", HighlightStyle{type_index("type"), default_library}},
    {"variable", HighlightStyle{type_index("variable"), 0}},
    {"variable.builtin", HighlightStyle{type_index("variable"), default_library}},
    {"variable.parameter", HighlightStyle{type_index("parameter"), 0}},
    {"parameter", HighlightStyle{type_index("parameter"), 0}},
    {"property", HighlightStyle{type_index("property"), 0}},
    {"module", HighlightStyle{type_index("namespace"), 0}},
    {"field", HighlightStyle{type_index("property"), 0}},
    {"attribute", HighlightStyle{type_index("decorator"), 0}},
    {"label", HighlightStyle{type_index("label"), 0}},
    // The code inside `"${...}"` is not part of the string.
    {"embedded", std::nullopt},
    {"none", std::nullopt},
}};

const Rule* rule_for(std::string_view capture) {
    const Rule* best = nullptr;
    for (const Rule& rule : rules) {
        const bool match = capture == rule.prefix ||
                           (capture.starts_with(rule.prefix) && capture[rule.prefix.size()] == '.');
        if (match && (best == nullptr || rule.prefix.size() > best->prefix.size())) {
            best = &rule;
        }
    }
    return best;
}

/// tree-sitter's maximum: a file-wide query must not drop colours.
constexpr std::uint32_t kMatchLimit = 0xFFFF;

/// Injections inside injections (ERB -> HTML -> JavaScript) end here.
constexpr int kMaxInjectionDepth = 3;

struct Paint {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    /// Nodes in the captured subtree: of two nodes spanning the same bytes the
    /// outer one has more.
    std::uint32_t nodes = 0;
    std::uint32_t pattern = 0;
    std::optional<HighlightStyle> style;
};

void check(const parse::RunResult& run) {
    if (run.cancelled) {
        throw core::Cancelled("lsp::highlight", "request cancelled", "none");
    }
}

bool blank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

/// Where the text of `node` ends. The parser reads `enum` where a file has the `typedef` of
/// `typedef NS_ENUM(NSInteger, State)` (parse/enum_macros.hpp): the whole word is the token.
std::uint32_t token_end(TSNode node, std::string_view source) {
    auto end = ts_node_end_byte(node);
    if (!ts_node_is_named(node) && parse::node_text(node, source) != ts_node_type(node)) {
        while (end < source.size() && analysis::extract::name_byte(source[end])) {
            ++end;
        }
    }
    return end;
}

// Outer to inner, earlier pattern to later: each paints over those before it.
std::vector<Highlight> paint(std::vector<Paint>& paints, std::string_view source) {
    std::ranges::stable_sort(paints, {}, [](const Paint& p) {
        return std::tuple(p.begin, ~p.end, ~p.nodes, p.pattern);
    });
    std::vector<Highlight> out;
    std::vector<const Paint*> open;
    std::uint32_t at = 0;
    const auto emit = [&](std::uint32_t end, const std::optional<HighlightStyle>& style) {
        // The blanks an outer token leaves between two inner ones are no token.
        if (style && at < end && !blank(source.substr(at, end - at))) {
            out.push_back({at, end, *style});
        }
        at = std::max(at, end);
    };
    const auto close_until = [&](std::uint32_t position) {
        while (!open.empty() && open.back()->end <= position) {
            emit(open.back()->end, open.back()->style);
            open.pop_back();
        }
    };
    for (const Paint& p : paints) {
        close_until(p.begin);
        if (!open.empty()) {
            emit(p.begin, open.back()->style);
        }
        at = std::max(at, p.begin);
        open.push_back(&p);
    }
    close_until(std::numeric_limits<std::uint32_t>::max());
    return out;
}

bool touches(const HighlightRequest& request, const Highlight& h) {
    return h.end > request.from && h.begin < request.to;
}

void keep_touching(std::vector<Highlight>& highlights, const HighlightRequest& request) {
    std::erase_if(highlights, [&](const Highlight& h) { return !touches(request, h); });
}

// One language's own captures over one tree, the tokens that touch the range.
std::vector<Highlight> layer(const HighlightRequest& request, const parse::Language& language,
                             TSNode root, const HighlightScan& scan) {
    const auto query = language.highlights();
    if (query == nullptr) {
        return {};
    }
    parse::RunOptions options{.match_limit = kMatchLimit, .stop = request.stop, .locals = nullptr};
    if (query->uses_locals()) {
        options.locals = scan.locals(language, root, request.source, request.stop);
    }
    std::vector<const Rule*> by_capture(query->capture_count());
    for (std::uint32_t id = 0; id < by_capture.size(); ++id) {
        by_capture[id] = rule_for(query->capture_name(id));
    }
    const auto painted = [&](std::uint32_t from, std::uint32_t to) {
        options.from = from;
        options.to = to;
        std::vector<Paint> paints;
        const auto collect = [&](const parse::Match& match) {
            for (const auto& capture : match.captures) {
                const Rule* rule = by_capture[capture.id];
                const auto begin = ts_node_start_byte(capture.node);
                const auto end = token_end(capture.node, request.source);
                if (rule != nullptr && begin < end && end > from && begin < to) {
                    paints.push_back({begin, end, ts_node_descendant_count(capture.node),
                                      match.pattern, rule->style});
                }
            }
        };
        check(parse::run_query(*query, root, request.source, options, collect));
        auto out = paint(paints, request.source);
        keep_touching(out, request);
        return out;
    };
    auto out = painted(request.from, request.to);
    // Where a token reaches past the range, captures out there still split it.
    if (!out.empty() && (out.front().begin < request.from || out.back().end > request.to)) {
        out = painted(std::min(request.from, out.front().begin),
                      std::max(request.to, out.back().end));
    }
    return out;
}

// `over` on top of `under`; both sorted and free of overlap, as is the result.
std::vector<Highlight> overlay(const std::vector<Highlight>& under,
                               const std::vector<Highlight>& over, std::string_view source) {
    if (over.empty()) {
        return under;
    }
    std::vector<Highlight> out;
    out.reserve(under.size() + over.size());
    auto next = over.begin();
    std::uint32_t covered = 0; // the end of the last `over` laid
    for (Highlight u : under) {
        u.begin = std::max(u.begin, covered);
        for (; next != over.end() && next->begin < u.end; ++next) {
            if (next->begin > u.begin && !blank(source.substr(u.begin, next->begin - u.begin))) {
                out.push_back({u.begin, next->begin, u.style});
            }
            out.push_back(*next);
            covered = next->end;
            u.begin = std::max(u.begin, covered);
        }
        if (u.begin < u.end && !blank(source.substr(u.begin, u.end - u.begin))) {
            out.push_back(u);
        }
    }
    out.insert(out.end(), next, over.end());
    return out;
}

// An injected node can span host text between its ranges (the HTML element
// around an ERB directive): only its own ranges are the guest's to paint.
std::vector<Highlight> clipped(const std::vector<Highlight>& guest, std::span<const TSRange> ranges,
                               std::string_view source) {
    std::vector<Highlight> out;
    auto range = ranges.begin();
    for (const Highlight& h : guest) {
        while (range != ranges.end() && range->end_byte <= h.begin) {
            ++range;
        }
        for (auto r = range; r != ranges.end() && r->start_byte < h.end; ++r) {
            const auto begin = std::max(h.begin, r->start_byte);
            const auto end = std::min(h.end, r->end_byte);
            if (begin < end && !blank(source.substr(begin, end - begin))) {
                out.push_back({begin, end, h.style});
            }
        }
    }
    return out;
}

// `ranges` without what lies outside `around`, both sorted and free of overlap.
std::vector<TSRange> within(std::span<const TSRange> ranges, std::span<const TSRange> around) {
    std::vector<TSRange> out;
    for (const TSRange& r : ranges) {
        auto a = std::ranges::upper_bound(around, r.start_byte, {}, &TSRange::end_byte);
        for (; a != around.end() && a->start_byte < r.end_byte; ++a) {
            const TSRange& first = a->start_byte > r.start_byte ? *a : r;
            const TSRange& last = a->end_byte < r.end_byte ? *a : r;
            out.push_back({first.start_point, last.end_point, first.start_byte, last.end_byte});
        }
    }
    return out;
}

// Two injections may claim the same text: the first keeps it.
void share_out(std::span<const std::unique_ptr<HighlightScan::Guest>> guests) {
    std::vector<std::pair<TSRange, HighlightScan::Guest*>> claims;
    for (const auto& guest : guests) {
        for (const TSRange& range : guest->ranges()) {
            claims.emplace_back(range, guest.get());
        }
    }
    std::ranges::stable_sort(claims, {}, [](const auto& c) { return c.first.start_byte; });
    std::uint32_t covered = 0;
    for (auto& [range, guest] : claims) {
        range.start_byte = std::max(range.start_byte, covered);
        if (range.start_byte < range.end_byte) {
            guest->add_own(range);
            covered = range.end_byte;
        }
    }
}

// The highlights that touch the request's range, each whole and in its colour. The tree was
// parsed from `around`, so an injection holds no more of the text than that.
std::vector<Highlight> highlight_tree(HighlightRequest request, const parse::Language& language,
                                      TSNode root, std::span<const TSRange> around, int depth,
                                      const HighlightScan& scan) {
    auto out = layer(request, language, root, scan);
    if (!out.empty()) { // an injection there splits these too
        request.from = std::min(request.from, out.front().begin);
        request.to = std::max(request.to, out.back().end);
    }
    if (request.registry == nullptr || depth == kMaxInjectionDepth) {
        return out;
    }
    std::vector<Highlight> laid;
    for (const auto& guest :
         scan.guests(language, *request.registry, root, request.source, around, request.stop)) {
        const auto own = guest->own();
        if (own.empty() || own.back().end_byte <= request.from ||
            own.front().start_byte >= request.to) {
            continue;
        }
        const auto tree = guest->tree(request.source, request.stop);
        const auto inner = highlight_tree(request, guest->language(), ts_tree_root_node(tree.get()),
                                          guest->ranges(), depth + 1, guest->scan());
        const auto painted = clipped(inner, own, request.source);
        laid.insert(laid.end(), painted.begin(), painted.end());
    }
    std::ranges::sort(laid, {}, &Highlight::begin);
    return overlay(out, laid, request.source);
}

} // namespace

std::span<const std::string_view> highlight_types() noexcept {
    return token_types;
}

std::span<const std::string_view> highlight_modifiers() noexcept {
    return token_modifiers;
}

std::string style_name(HighlightStyle style) {
    std::string out(token_types.at(style.type));
    for (std::size_t i = 0; i < token_modifiers.size(); ++i) {
        if ((style.modifiers >> i & 1U) != 0) {
            out += "." + std::string(token_modifiers[i]);
        }
    }
    return out;
}

const parse::LocalsIndex* HighlightScan::locals(const parse::Language& language, TSNode root,
                                                std::string_view source,
                                                const std::stop_token& stop) const {
    locals_once_.call([&] {
        const auto queries = language.queries();
        if (queries.scope_query() == nullptr) {
            return;
        }
        parse::RunResult run;
        auto read = parse::LocalsIndex::build(
            *queries.scope_query(), root, source,
            {.match_limit = kMatchLimit, .stop = stop, .locals = nullptr}, run);
        check(run);
        locals_ = std::move(read);
    });
    return locals_ ? &*locals_ : nullptr;
}

HighlightScan::HighlightScan() = default;
HighlightScan::~HighlightScan() = default;

std::span<const std::unique_ptr<const HighlightScan::Guest>>
HighlightScan::guests(const parse::Language& language, const parse::LanguageRegistry& registry,
                      TSNode root, std::string_view source, std::span<const TSRange> around,
                      const std::stop_token& stop) const {
    guests_once_.call([&] {
        const auto queries = language.queries();
        if (queries.injections() == nullptr) {
            return;
        }
        const auto scan =
            parse::find_injections(*queries.injections(), root, source,
                                   {.match_limit = kMatchLimit, .stop = stop, .locals = nullptr});
        check(scan.run);
        std::vector<std::unique_ptr<Guest>> found;
        for (const auto& region : scan.regions) {
            if (const auto* guest = registry.find_by_name(region.language_name)) {
                found.push_back(std::make_unique<Guest>(*guest, within(region.ranges, around)));
            }
        }
        share_out(found);
        guests_.assign(std::make_move_iterator(found.begin()),
                       std::make_move_iterator(found.end()));
    });
    return guests_;
}

parse::TreeHandle HighlightScan::Guest::tree(std::string_view source,
                                             const std::stop_token& stop) const {
    tree_once_.call([&] {
        auto parsed = parse::parse({.language = language_->ts_language(),
                                    .bytes = source,
                                    .old_tree = nullptr,
                                    .included_ranges = ranges_},
                                   stop);
        if (!parsed) {
            throw core::Cancelled("lsp::highlight", "request cancelled", "none");
        }
        tree_ = std::move(parsed).value();
    });
    return parse::TreeHandle{ts_tree_copy(tree_.get())};
}

std::vector<Highlight> highlight(const HighlightRequest& request) {
    if (request.from >= request.to) {
        return {}; // nothing overlaps an empty range
    }
    const TSRange whole{{0, 0}, {UINT32_MAX, UINT32_MAX}, 0, UINT32_MAX};
    const HighlightScan own;
    auto out = highlight_tree(request, *request.language, request.root, std::span(&whole, 1), 0,
                              request.scan == nullptr ? own : *request.scan);
    keep_touching(out, request);
    return out;
}

} // namespace ulsp::lsp
