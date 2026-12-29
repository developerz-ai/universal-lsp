#include "rust_path_refs.hpp"

#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

/// What a path in one of these names is read as something else, or is no use.
constexpr std::array kNoValue{Text{"attribute"},       Text{"macro_invocation"},
                              Text{"scoped_use_list"}, Text{"use_as_clause"},
                              Text{"use_declaration"}, Text{"use_list"},
                              Text{"use_wildcard"},    Text{"visibility_modifier"}};

} // namespace

void rust_path_refs(TSNode path, std::string_view source,
                    const std::function<void(RefContext, TSNode)>& use) {
    // `Color` of `Color::Red`. `Self` is the type around it.
    const auto type = [&](TSNode name) {
        const auto text = parse::node_text(name, source);
        if (!text.empty() && text.front() >= 'A' && text.front() <= 'Z' && text != "Self") {
            use(RefContext::type, name);
        }
    };
    const auto name = parse::field(path, "name");
    const auto before = parse::field(path, "path");
    if (!ts_node_is_null(before) && Text(ts_node_type(before)) == "identifier") {
        type(before);
    }
    const auto around = parse::parent_of(path);
    if (ts_node_is_null(around) || Text(ts_node_type(name)) != "identifier") {
        return;
    }
    const Text holder = ts_node_type(around);
    if (holder == "scoped_identifier" || holder == "scoped_type_identifier") {
        type(name);
    } else if (std::ranges::find(kNoValue, holder) == kNoValue.end()) {
        use(RefContext::read, name);
    }
}

} // namespace ulsp::analysis::extract::detail
