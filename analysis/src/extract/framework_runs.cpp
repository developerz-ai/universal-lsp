#include "framework_runs.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "def_attributes.hpp"
#include "refs_rows.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using plugin::RunRule;

TSNode field(TSNode node, std::string_view name) {
    return ts_node_is_null(node) ? TSNode{}
                                 : ts_node_child_by_field_name(
                                       node, name.data(), static_cast<std::uint32_t>(name.size()));
}

bool is(TSNode node, std::string_view type) {
    return !ts_node_is_null(node) && std::string_view(ts_node_type(node)) == type;
}

bool has(const std::vector<std::string>& words, std::string_view word) {
    return std::ranges::find(words, word) != words.end();
}

/// Whose method runs: a receiver type as Refs::receiver_type has it, or none told.
struct RunOn {
    std::string type;
    TypeVia via = TypeVia::none;
};

class FrameworkRuns {
public:
    FrameworkRuns(FileFacts& facts, std::span<const RunRule> rules, TSNode root,
                  std::string_view source)
        : facts_(facts), rules_(rules), root_(root), source_(source),
          ruby_(facts.language == "ruby"), php_(facts.language == "php") {}

    void add() {
        const auto& refs = facts_.refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (refs.context[r] != RefContext::call || refs.keyword_owner(r) != nullptr ||
                facts_.quoted_at(refs.range[r].bytes.begin) != kNone) {
                continue;
            }
            const std::string word(facts_.str(refs.name[r]));
            for (const auto& rule : rules_) {
                if (has(rule.calls, word)) {
                    called(r, rule);
                }
                if (has(rule.given, word)) {
                    given(r, rule);
                }
            }
        }
        insert_refs(facts_, std::move(found_));
    }

private:
    /// The syntax node of the name of call `r`.
    TSNode name_of(std::uint32_t r) const {
        const auto at = facts_.refs.range[r].bytes;
        return ts_node_named_descendant_for_byte_range(root_, at.begin, at.end);
    }

    std::string_view text(TSNode node) const { return parse::node_text(node, source_); }

    /// `r` is a call on the class, or on what holds it or an instance.
    void called(std::uint32_t r, const RunRule& rule) {
        const auto on = ruby_ ? on_ruby(r, rule) : on_facts(r);
        if (on && (!rule.common || on->via != TypeVia::none)) {
            auto behind = r;
            put(r, rule, facts_.refs.range[r], *on, behind);
        }
    }

    /// What `r` is given instances to run.
    void given(std::uint32_t r, const RunRule& rule) {
        const auto call = parse::parent_of(name_of(r));
        bool told = false;
        auto behind = r; // each class it is given stands after the one before
        for (const TSNode argument : parse::named_children(field(call, "arguments"))) {
            made(argument, [&](TSNode type) {
                told = true;
                put(r, rule, range_of(type), {std::string(text(type)), TypeVia::type}, behind);
            });
        }
        if (!told && !rule.common) {
            put(r, rule, facts_.refs.range[r], {}, behind);
        }
    }

    /// `found(type)` for each class that `node` makes an instance of: `SyncJob.new(1)`, a list
    /// of them, `ids.map { |id| SyncJob.new(id) }`; PHP's `new SyncJob(1)`.
    template <class Found>
    void made(TSNode node, const Found& found, int depth = 0) const {
        constexpr int deepest = 16; // lists in lists: far past what anybody writes
        if (depth > deepest) {
            return;
        }
        if (is(node, "argument") || is(node, "array") || is(node, "array_creation_expression") ||
            is(node, "array_element_initializer")) {
            for (const TSNode child : parse::named_children(node)) {
                made(child, found, depth + 1);
            }
        } else if (is(node, "object_creation_expression")) {
            for (const TSNode child : parse::named_children(node)) {
                if (is(child, "name") || is(child, "qualified_name")) {
                    found(child);
                    return;
                }
            }
        } else if (ruby_ && is(node, "call")) {
            const auto type = field(node, "receiver");
            const auto method = text(field(node, "method"));
            if (constant(type) && method == "new") {
                found(type);
            } else if (gives_what_its_block_does(method)) {
                made(last_of(field(field(node, "block"), "body")), found, depth + 1);
            }
        }
    }

    /// `map` and its kind. `each` gives what it is called on.
    static bool gives_what_its_block_does(std::string_view method) {
        return method == "map" || method == "collect" || method == "flat_map" ||
               method == "collect_concat" || method == "filter_map";
    }

    /// The statement whose value a block gives; a null node for none.
    static TSNode last_of(TSNode body) {
        TSNode last{};
        for (const TSNode child : parse::named_children(body)) {
            last = ts_node_is_extra(child) ? last : child;
        }
        return last;
    }

    static bool constant(TSNode node) {
        return is(node, "constant") || is(node, "scope_resolution");
    }

    /// Ruby: what call `r` is made on, once what stands between is taken off. Nothing: it cannot
    /// run the method.
    std::optional<RunOn> on_ruby(std::uint32_t r, const RunRule& rule) const {
        const auto name = name_of(r);
        const auto call = parse::parent_of(name);
        const bool on_something = is(call, "call") && ts_node_eq(field(call, "method"), name);
        auto on = on_something ? field(call, "receiver") : TSNode{};
        bool direct = true;
        while (is(on, "call") && has(rule.through, text(field(on, "method")))) {
            on = field(on, "receiver");
            direct = false;
        }
        if (constant(on)) {
            return RunOn{std::string(text(on)), TypeVia::type};
        }
        const bool of_instance =
            is(on, "call") && text(field(on, "method")) == "class" &&
            (ts_node_is_null(field(on, "receiver")) || is(field(on, "receiver"), "self"));
        if (ts_node_is_null(on) || is(on, "self") || of_instance) {
            return rule.common ? std::nullopt : on_self(facts_.refs.enclosing[r], of_instance);
        }
        return direct ? on_facts(r) : std::optional(RunOn{});
    }

    /// `perform_later(1)` in a class method, `self.class.perform_later(1)` in one of an instance:
    /// the class around `def`. In a module it is whichever takes that in.
    std::optional<RunOn> on_self(std::uint32_t def, bool of_instance) const {
        const auto& defs = facts_.defs;
        while (def != kNone && defs.kind[def] != DefKind::method && !owns_members(defs.kind[def])) {
            def = defs.parent[def];
        }
        bool on_class = true; // the body of the class
        if (def != kNone && defs.kind[def] == DefKind::method) {
            on_class = of_instance || (defs.modifiers[def] & modifier::static_) != 0;
            def = defs.parent[def];
        }
        if (def == kNone || defs.kind[def] != DefKind::class_) {
            return RunOn{};
        }
        if (!on_class) {
            return std::nullopt; // no instance has it bare
        }
        return RunOn{"::" + std::string(facts_.str(defs.qualified_name[def])), TypeVia::type};
    }

    /// What the facts say `r` is called on: a class by its name, before `::` alone where that is
    /// written so, or a value of a type.
    std::optional<RunOn> on_facts(std::uint32_t r) const {
        const auto& refs = facts_.refs;
        const auto receiver = facts_.str(refs.receiver[r]);
        if (php_) {
            const bool named = refs.receiver_is_path[r] != 0 && !receiver.empty() &&
                               name_like(receiver.front()) && receiver != "self" &&
                               receiver != "static" && receiver != "parent";
            return named ? std::optional(RunOn{std::string(receiver), TypeVia::type})
                         : std::nullopt;
        }
        std::string_view type = facts_.str(refs.receiver_type[r]);
        // `Resize()` of a class that another file has: its name is all that is known here.
        const auto known = refs.receiver_via[r] == TypeVia::none          ? receiver
                           : refs.receiver_via[r] == TypeVia::call_result ? type
                                                                          : std::string_view{};
        if (!ruby_ && class_like(known)) {
            return RunOn{std::string(known), TypeVia::type};
        }
        if (receiver.empty() || refs.receiver_via[r] == TypeVia::none || type == kUndecided) {
            return RunOn{};
        }
        // `Job .`, the class itself: what runs is of an instance. Python's `Job . __new__()~.` is
        // one that it makes, where a base of it is in another file.
        const std::string itself = " " + std::string(kClassItself);
        const std::string made = itself + " __new__()~" + std::string(kClassItself);
        const bool instance = type.ends_with(made);
        const bool on_class = instance || type.ends_with(itself);
        type.remove_suffix(instance ? made.size() : on_class ? itself.size() : 0);
        const bool one = first_step(held(type).type) == held(type).type.size();
        return RunOn{std::string(type), on_class && one ? TypeVia::type : refs.receiver_via[r]};
    }

    /// `Resize`, `tasks.Resize`: a class by the custom of the language.
    static bool class_like(std::string_view name) {
        const auto last = name.substr(name.rfind('.') + 1); // npos + 1 is 0
        return !last.empty() && last.front() >= 'A' && last.front() <= 'Z' &&
               std::ranges::all_of(name, [](char c) { return c == '.' || name_byte(c); });
    }

    static bool name_like(char c) {
        return c == '\\' || c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               static_cast<unsigned char>(c) >= 0x80;
    }

    /// `behind`: `call`, or where the last one it was put for stands.
    void put(std::uint32_t call, const RunRule& rule, Range range, const RunOn& on,
             std::uint32_t& behind) {
        const auto told = on.via == TypeVia::none ? facts_.str(facts_.refs.receiver[call])
                                                  : std::string_view(on.type);
        const std::string receiver = std::string(kRun) + std::string(told);
        // Behind all that stands before it or has its place: the call, or the class it is given.
        const auto& places = facts_.refs.range;
        while (behind + 1 < places.size() && places[behind + 1].bytes.begin <= range.bytes.begin &&
               range.bytes.begin != places[call].bytes.begin) {
            ++behind;
        }
        found_.push_back({.behind = behind,
                          .context = RefContext::call,
                          .name = keep(rule.method),
                          .range = range,
                          .enclosing = facts_.refs.enclosing[call],
                          .receiver = keep(receiver),
                          .type = keep(on.type),
                          .via = on.via,
                          .guarded = facts_.refs.guarded[call]});
    }

    StrRef keep(const std::string& text) {
        const auto [it, fresh] = kept_.try_emplace(text);
        if (fresh && !text.empty()) {
            it->second = {.offset = static_cast<std::uint32_t>(facts_.strings.size()),
                          .length = static_cast<std::uint32_t>(text.size())};
            facts_.strings += text;
        }
        return it->second;
    }

    FileFacts& facts_;
    std::span<const RunRule> rules_;
    TSNode root_;
    std::string_view source_;
    bool ruby_;
    bool php_;
    std::vector<NewRef> found_;
    std::map<std::string, StrRef> kept_;
};

} // namespace

void add_framework_runs(FileFacts& facts, std::span<const RunRule> rules, TSNode root,
                        std::string_view source) {
    if (!rules.empty()) {
        FrameworkRuns(facts, rules, root, source).add();
    }
}

} // namespace ulsp::analysis::extract::detail
