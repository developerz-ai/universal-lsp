#include "ruby_rebinds.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <algorithm>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

TSNode field(TSNode node, std::string_view name) {
    return ts_node_is_null(node) ? node
                                 : ts_node_child_by_field_name(
                                       node, name.data(), static_cast<std::uint32_t>(name.size()));
}

std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : ts_node_type(node);
}

struct Method {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::string_view name;
    std::vector<std::string_view> takes; // its parameters, `&` one without a name
};

/// `block` of `&block` and of `block`, `&` of a lone `&`; empty for any other argument.
std::string_view passed_on(TSNode argument, std::string_view source) {
    const auto type = type_of(argument);
    if (type == "identifier") {
        return parse::node_text(argument, source);
    }
    if (type != "block_argument" && type != "block_parameter") {
        return {};
    }
    const TSNode named = ts_node_named_child(argument, 0);
    return ts_node_is_null(named) ? std::string_view{"&"} : parse::node_text(named, source);
}

class Rebinding {
public:
    explicit Rebinding(std::string_view source) : source_(source) {}

    void visit(TSNode node) {
        const auto type = type_of(node);
        while (!open_.empty() && methods_[open_.back()].end <= ts_node_start_byte(node)) {
            open_.pop_back();
        }
        if (type == "method" || type == "singleton_method") {
            Method method{.start = ts_node_start_byte(node),
                          .end = ts_node_end_byte(node),
                          .name = parse::node_text(field(node, "name"), source_),
                          .takes = {}};
            for (const TSNode each : parse::named_children(field(node, "parameters"))) {
                if (const auto name = passed_on(each, source_); !name.empty()) {
                    method.takes.push_back(name);
                }
            }
            open_.push_back(methods_.size());
            methods_.push_back(std::move(method));
        } else if (type == "call" && !open_.empty()) {
            const auto to = parse::node_text(field(node, "method"), source_);
            const auto& takes = methods_[open_.back()].takes;
            for (const TSNode each : parse::named_children(field(node, "arguments"))) {
                const auto name = passed_on(each, source_);
                if (!name.empty() && std::ranges::find(takes, name) != takes.end() &&
                    (type_of(each) == "block_argument" || !ruby_evaluates(to))) {
                    handed_by_[to].push_back(open_.back());
                }
            }
        }
    }

    void give(std::pmr::unordered_set<std::uint32_t>& found) {
        std::vector<std::string_view> names;
        for (const auto& [to, by] : handed_by_) {
            if (ruby_evaluates(to)) {
                names.push_back(to);
            }
        }
        while (!names.empty()) {
            const auto by = handed_by_.find(names.back());
            names.pop_back();
            if (by == handed_by_.end()) {
                continue;
            }
            for (const auto method : by->second) {
                if (found.insert(methods_[method].start).second) {
                    names.push_back(methods_[method].name);
                }
            }
        }
    }

private:
    std::string_view source_;
    std::vector<Method> methods_;
    std::vector<std::size_t> open_; // those around, by their place in methods_
    /// What a method hands its parameters to: who does.
    std::unordered_map<std::string_view, std::vector<std::size_t>> handed_by_;
};

} // namespace

std::pmr::unordered_set<std::uint32_t> ruby_rebinding(TSNode root, std::string_view source,
                                                      std::pmr::memory_resource* scratch) {
    std::pmr::unordered_set<std::uint32_t> found(scratch);
    if (source.find("_eval") == std::string_view::npos &&
        source.find("_exec") == std::string_view::npos) {
        return found;
    }
    Rebinding rebinding(source);
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        rebinding.visit(cursor.node());
        more = ts_tree_cursor_goto_first_child(cursor.get()) ||
               ts_tree_cursor_goto_next_sibling(cursor.get());
        while (!more && ts_tree_cursor_goto_parent(cursor.get())) {
            more = ts_tree_cursor_goto_next_sibling(cursor.get());
        }
    }
    rebinding.give(found);
    return found;
}

std::string ruby_blocks_around(TSNode name, std::string_view source) {
    constexpr int kMaxSteps = 256; // up from the call: far past what anybody nests
    std::vector<std::string_view> found;
    TSNode at = parse::parent_of(name);
    for (int step = 0; step < kMaxSteps && !ts_node_is_null(at); ++step) {
        const auto type = type_of(at);
        if (type == "class" || type == "module" || type == "singleton_class" || type == "method" ||
            type == "singleton_method") {
            break; // `self` is another's from here on
        }
        const TSNode call = parse::parent_of(at);
        const TSNode on =
            type == "block" || type == "do_block" ? field(call, "receiver") : TSNode{};
        if ((type == "block" || type == "do_block") &&
            (ts_node_is_null(on) || type_of(on) == "self")) {
            if (std::ranges::find(found, kOwnBlock) == found.end()) {
                found.push_back(kOwnBlock);
            }
        } else if (!ts_node_is_null(on)) {
            auto method = parse::node_text(field(call, "method"), source);
            const auto made = parse::node_text(on, source);
            const auto whole = made.substr(made.starts_with("::") ? 2 : 0);
            if ((method == "new" && (whole == "Class" || whole == "Module" || whole == "Struct")) ||
                (method == "define" && whole == "Data")) {
                method = "instance_eval";
            }
            if (!method.empty() && std::ranges::find(found, method) == found.end()) {
                found.push_back(method);
            }
        }
        at = call;
    }
    std::string out;
    for (const auto each : found) {
        out += (out.empty() ? "" : " ") + std::string(each);
    }
    return out;
}

} // namespace ulsp::analysis::extract::detail
