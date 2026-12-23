#include "cpp_given.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "text_scan.hpp"

#include <algorithm>

namespace ulsp::analysis::extract::detail {

void CppGivenNames::call(TSNode node, std::string_view source) {
    const auto function = field_of(node, Field::function);
    const auto list = field_of(node, Field::arguments);
    if (ts_node_is_null(function) || type_of(list) != "argument_list") {
        return;
    }
    // A function's own path or an object's member is no macro.
    const auto to = parse::node_text(function, source);
    const auto name = to.substr(to.starts_with("::") ? 2 : 0);
    if (name.empty() || ident_starting_at(source, static_cast<std::uint32_t>(
                                                      name.data() - source.data())) != name) {
        return;
    }
    // Between commas: `AT(struct s, port)` has three children, one of them an error.
    std::uint8_t index = 0;
    bool starts = true;
    for (const TSNode child : parse::children(list)) {
        if (type_of(child) == ",") {
            index = index == UINT8_MAX ? index : static_cast<std::uint8_t>(index + 1);
            starts = true;
        } else if (starts && ts_node_is_named(child) && type_of(child) != "comment") {
            add(ts_node_start_byte(child), to, index);
            starts = false;
        }
    }
}

void CppGivenNames::finish(FileFacts& facts, Interner& intern) {
    std::ranges::stable_sort(words_, {}, &Word::at);
    const auto& refs = facts.refs;
    auto& given = facts.cpp.edit().given;
    auto word = words_.begin();
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto at = refs.range[r].bytes.begin;
        while (word != words_.end() && word->at < at) {
            ++word;
        }
        if (word != words_.end() && word->at == at && refs.receiver[r].length == 0) {
            given.ref.push_back(r);
            given.to.push_back(intern(word->to));
            given.index.push_back(word->index);
        }
    }
}

} // namespace ulsp::analysis::extract::detail
