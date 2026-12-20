#include "cpp_receivers.hpp"

#include "analysis/parse/children.hpp"
#include "cpp_declarators.hpp"

#include <algorithm>

namespace ulsp::analysis::extract::detail {

void CppReceivers::declaration(TSNode node) {
    const auto type = field_of(node, Field::type);
    auto children = parse::children(node);
    for (auto child = children.begin(); child != children.end(); ++child) {
        const char* const field = child.field();
        if (field == nullptr || std::string_view(field) != "declarator") {
            continue;
        }
        // `auto x = f();` outside a function: whoever names `x` may be in
        // another file, where `f` means something else.
        if (auto one = cpp_declared(type, *child, source_); one.type.ends_with("{}")) {
            one.type.resize(one.type.size() - 2);
            if (one.type.find(' ') == std::string::npos) {
                declared_.push_back({ts_node_start_byte(one.name), std::move(one.type)});
            }
        }
    }
}

void CppReceivers::call(TSNode node) {
    const auto function = field_of(node, Field::function);
    if (type_of(function) != "field_expression") {
        return;
    }
    auto name = field_of(function, Field::field);
    if (type_of(name) == "template_method") {
        name = field_of(name, Field::name);
    }
    if (auto on = cpp_receiver(function, source_); !on.empty() && !ts_node_is_null(name)) {
        called_.push_back({ts_node_start_byte(name), std::move(on)});
    }
}

void CppReceivers::read(CppLocals& locals) const {
    for (const auto* rows : {&declared_, &called_}) {
        for (const auto& row : *rows) {
            locals.reads(row.type, row.at);
        }
    }
}

void CppReceivers::finish(FileFacts& facts, Interner& intern, const CppLocals& locals) const {
    auto declared = declared_;
    auto called = called_;
    std::ranges::sort(declared, {}, &Typed::at);
    std::ranges::sort(called, {}, &Typed::at);
    const auto sorted = [&](const std::vector<Typed>& rows, std::uint32_t at) -> const Typed* {
        const auto row = std::ranges::lower_bound(rows, at, {}, &Typed::at);
        return row == rows.end() || row->at != at ? nullptr : &*row;
    };
    auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (const auto* row = sorted(declared, defs.name_range[d].bytes.begin)) {
            defs.type[d] = intern(row->type);
        }
    }
    auto& refs = facts.refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto* row =
            refs.receiver[r].length == 0 ? nullptr : sorted(called, refs.range[r].bytes.begin);
        if (row == nullptr) {
            continue;
        }
        if (const auto on = locals.expanded(row->type, row->at, facts); !on.empty()) {
            refs.receiver_type[r] = intern(on);
            refs.receiver_via[r] = TypeVia::member_path;
        }
    }
}

} // namespace ulsp::analysis::extract::detail
