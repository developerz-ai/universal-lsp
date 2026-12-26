#include "ruby_visibility.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/query_runner.hpp"
#include "ruby_functions.hpp"
#include "ruby_rebinds.hpp"

#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : ts_node_type(node);
}

/// The methods of one body: what each is called, and whether it is private so far.
class Body {
public:
    explicit Body(std::string_view source) : source_(source) {}

    void statement(TSNode node) {
        const auto type = type_of(node);
        if (type == "method") {
            define(field(node, "name"), node, following_);
        }
        const bool call = type == "call" && ts_node_is_null(field(node, "receiver"));
        if (!call && type != "identifier") {
            return;
        }
        const auto word = parse::node_text(call ? field(node, "method") : node, source_);
        const auto arguments = call ? field(node, "arguments") : TSNode{};
        if (word.starts_with("attr_")) {
            attributes(node, following_);
            return;
        }
        const bool hides = word == "private";
        if (!hides && word != "public" && word != "protected" && word != "module_function") {
            return;
        }
        if (ts_node_is_null(arguments) || ts_node_named_child_count(arguments) == 0) {
            following_ = hides;
        }
        for (const TSNode argument : parse::named_children(arguments)) {
            named(argument, hides);
        }
    }

    void give(std::pmr::unordered_set<std::uint32_t>& found) const {
        found.insert(private_.begin(), private_.end());
    }

private:
    void define(TSNode name, TSNode node, bool hidden) {
        const auto start = ts_node_start_byte(node);
        latest_.insert_or_assign(text(name), start);
        set(start, hidden);
    }

    void set(std::uint32_t start, bool hidden) {
        if (hidden) {
            private_.insert(start);
        } else {
            private_.erase(start);
        }
    }

    /// `attr_reader :total`: the symbol is what defines `total`.
    void attributes(TSNode call, bool hidden) {
        for (const TSNode each : parse::named_children(field(call, "arguments"))) {
            if (type_of(each) == "simple_symbol") {
                define(each, each, hidden);
            }
        }
    }

    /// `private def total`, `private :total`, `private attr_reader :total`.
    void named(TSNode argument, bool hidden) {
        const auto type = type_of(argument);
        if (type == "method") {
            define(field(argument, "name"), argument, hidden);
        } else if (type == "simple_symbol" || type == "string") {
            if (const auto known = latest_.find(text(argument)); known != latest_.end()) {
                set(known->second, hidden);
            }
        } else if (type == "call" &&
                   parse::node_text(field(argument, "method"), source_).starts_with("attr_")) {
            attributes(argument, hidden);
        } else if (!hidden) {
            private_.clear(); // `public(*NAMES)`: it may be any of them
        }
    }

    /// `total` of `total`, `:total` and `"total"`.
    std::string_view text(TSNode name) const {
        auto out = parse::node_text(name, source_);
        const auto type = type_of(name);
        const bool quoted = type == "string" && out.size() > 1;
        out.remove_prefix(quoted || type == "simple_symbol" ? 1 : 0);
        out.remove_suffix(quoted ? 1 : 0);
        return out;
    }

    std::string_view source_;
    std::unordered_map<std::string_view, std::uint32_t> latest_;
    std::unordered_set<std::uint32_t> private_;
    bool following_ = false; // after a bare `private`
};

} // namespace

void ruby_private_methods(TSNode owner, std::string_view source,
                          std::pmr::unordered_set<std::uint32_t>& found) {
    std::vector<TSNode> owners{owner};
    while (!owners.empty()) {
        const auto body = field(owners.back(), "body");
        owners.pop_back();
        Body methods(source);
        for (const TSNode child : parse::named_children(body)) {
            methods.statement(child);
            if (type_of(child) == "singleton_class") {
                owners.push_back(child);
            }
        }
        methods.give(found);
    }
}

void RubyMethods::read(DefKind kind, TSNode node, bool on_class, bool alone, HeadAttributes& head) {
    if (kind == DefKind::module) {
        ruby_module_functions(node, source_, exposed_);
    }
    if (kind == DefKind::module || kind == DefKind::class_) {
        ruby_private_methods(node, source_, private_);
        return;
    }
    const auto start = ts_node_start_byte(node);
    if (alone && other_self_.innermost(start, ts_node_end_byte(node))) {
        head.modifiers |= modifier::receiver;
    }
    if (kind == DefKind::method) {
        if (!rebinding_) {
            rebinding_ = ruby_rebinding(ts_tree_root_node(node.tree), source_, scratch_);
        }
        head.modifiers |= rebinding_->contains(start) ? modifier::rebinds : 0U;
    }
    if (kind == DefKind::method && private_.contains(start)) {
        head.visibility = Visibility::private_;
    }
    if (on_class || (kind == DefKind::method && exposed_.contains(start))) {
        head.modifiers |= modifier::static_;
    }
}

} // namespace ulsp::analysis::extract::detail
