#include "analysis/extract/csharp_type_identity.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "argument_counts.hpp"
#include "associations.hpp"
#include "checked_classes.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "constructors.hpp"
#include "def_attributes.hpp"
#include "function_arity.hpp"
#include "implicit_names.hpp"
#include "interner.hpp"
#include "java_switch.hpp"
#include "jvm_receiver.hpp"
#include "keyword_owner.hpp"
#include "lexical_hints.hpp"
#include "nested_spans.hpp"
#include "own_block_heads.hpp"
#include "python_super.hpp"
#include "python_values.hpp"
#include "refs_rows.hpp"
#include "ruby_rebinds.hpp"
#include "swift_labels.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr std::string_view kSelf = "self";
constexpr std::string_view kSigil = "sigil_name"; // `m` of Elixir's `~m(1 usd)`

/// Where `text` starts in `source`, or `otherwise` when it is not a piece of it
/// (`?`, empty).
std::uint32_t spelled_at(std::string_view text, std::string_view source, std::uint32_t otherwise) {
    const auto* begin = source.data();
    const auto* end = begin + source.size();
    if (text.empty() || std::less<>{}(text.data(), begin) ||
        !std::less_equal<>{}(text.data() + text.size(), end)) {
        return otherwise;
    }
    return static_cast<std::uint32_t>(text.data() - begin);
}

/// The receiver a pattern names with `@qualifier` where no `.` spells one: the
/// type of `new Item { Id = 1 }`, the class of `\Shop\Store::$count`. A name
/// is identifier bytes, any non-ASCII one included (`Café`: C# and PHP names
/// are Unicode), joined by `.` or PHP's `\`; anything else (`new() { Id = 1 }`,
/// `$class::$count`) is an expression's. In Rust a type's whole path: of `Vec::<u8>::new()`
/// it is a path to go on from, of a field in `a::Config { limit: 1 }` it is not. Each use in a
/// chain has all before it as its receiver: one that goes on for longer than names do is `?`.
Receiver stated_receiver(TSNode qualifier, std::string_view source, bool rust, bool call) {
    constexpr std::size_t longest = 256;
    const auto text = parse::node_text(qualifier, source);
    const bool name =
        !text.empty() && text.size() <= longest && std::ranges::all_of(text, [rust](char c) {
            const auto byte = static_cast<unsigned char>(c);
            return c == '.' || c == '\\' || c == '_' || byte >= 0x80 || std::isalnum(byte) != 0 ||
                   (rust && c == ':');
        });
    if (!name) {
        return {.text = "?"};
    }
    return {.text = text,
            .path = rust ? call : text.find_first_of(".\\") != std::string_view::npos};
}

/// Swift's `return .red`: of whatever type is wanted there, so any enum's case may be
/// meant. The grammar takes a variable called `copy` for the operator, and `copy.count`
/// for one of these.
bool implicit_member(TSNode name, std::string_view source) {
    const auto at = ts_node_start_byte(name);
    const auto type = [](TSNode n) { return parse::type_of(n); };
    auto around = parse::parent_of(name);
    if (at == 0 || source[at - 1] != '.' || type(around) == "navigation_suffix") {
        return false;
    }
    while (type(around) == "prefix_expression" || type(around) == "call_expression" ||
           type(around) == "navigation_expression") {
        around = parse::parent_of(around);
    }
    return type(around) != "consume_expression";
}

/// `def cart_total` that a call makes calls `total` on `cart`: a constant by its name, and what
/// else than a name is written there on nothing told.
std::string_view delegate_receiver(const RubyDelegate& delegate) {
    return delegate.on.empty() || delegate.on == "class" ? std::string_view("?") : delegate.on;
}

/// delegate_path() from the class that has method `def` of `f`; "" where no class with a name
/// does: what takes a module in has what its methods call.
std::string handed_through(const FileFacts& f, const RubyDelegate& delegate, std::uint32_t def) {
    const auto owner = def == kNone ? kNone : f.defs.parent[def];
    if (owner == kNone || f.defs.kind[owner] != DefKind::class_) {
        return {};
    }
    return delegate_path(delegate, f.str(f.defs.qualified_name[owner]),
                         (f.defs.modifiers[def] & modifier::static_) != 0);
}

} // namespace

void Collector::add_refs(FileFacts& f, Interner& intern, const ReceiverRules& receivers,
                         Rows& rows) {
    // Document order, then the most specific context of a name first. The
    // order is computed once per reference: comparing through the nodes costs
    // six calls into the tree per comparison, and the sort was most of finalize.
    struct Slot {
        std::uint64_t span; // span_key: start, then end
        // provided, also, context (most specific first), owner, guarded, unnamed
        std::uint32_t rank;
        std::uint32_t index;
    };

    const bool rust = f.language == "rust";
    std::pmr::vector<Slot> order(scratch_);
    order.reserve(refs_.size());
    for (std::uint32_t i = 0; i < refs_.size(); ++i) {
        const RawRef& r = refs_[i];
        // ref_context_rank is a small non-negative number: eight bits hold it.
        const auto less_specific =
            static_cast<std::uint32_t>(0xFF - ref_context_rank(r.context)) & 0xFFU;
        // An owner a name says, one an expression is (`{Side: 2}` in a list), none.
        const std::uint32_t owner = ts_node_is_null(r.owner) ? 2
                                    : stated_receiver(r.owner, source_, rust, false).text == "?"
                                        ? 1
                                        : 0;
        order.push_back({span_key(r.name),
                         (r.provided ? 0U : 1U << 17U) | (std::uint32_t{r.also} << 16U) |
                             (less_specific << 4U) | (owner << 2U) |
                             (std::uint32_t{r.guarded} << 1U) | std::uint32_t{r.unnamed},
                         i});
    }
    std::ranges::sort(order, [](const Slot& a, const Slot& b) {
        return std::tie(a.span, a.rank, a.index) < std::tie(b.span, b.rank, b.index);
    });
    const bool python = f.language == "python";
    const bool ruby = f.language == "ruby";
    const bool java = f.language == "java";
    const bool swift = f.language == "swift";
    const bool go = f.language == "go";
    const bool kotlin = f.language == "kotlin";
    // ECMAScript: where a name an import binds is read. It is no local's there, which
    // leaves no reference (facts.scm).
    const bool script = ecmascript(f.language);
    CheckedClasses checked(script ? source_ : std::string_view{});
    ExtendedTypes extended(f, source_);
    const bool counted = counts_arguments(f.language);
    JavaSwitches switches(source_);
    std::pmr::vector<std::uint32_t> stack(scratch_);
    const MemberSyntax syntax{.arrow = receivers.arrow,
                              .colon = receivers.colon,
                              .type_call = receivers.type_call,
                              .backslash = f.language == "php",
                              .decorator = python || script,
                              .global = f.language == "cpp" || f.language == "rust"
                                            ? GlobalPath::after_operator
                                        : ruby ? GlobalPath::after_space
                                               : GlobalPath::none,
                              .plain_self = f.language == "c"};
    // `auto size() const -> Size;`: in C++ a type behind an arrow is what is returned, and no
    // member.
    auto type_syntax = syntax;
    type_syntax.arrow = syntax.arrow && f.language != "cpp";
    std::ranges::sort(skips_, {}, [](const Skip& s) { return s.at.begin; });
    auto skip = skips_.begin();
    std::uint32_t next_def = 0;
    const auto runs = name_runs(rows);
    std::pair previous{~std::uint64_t{0}, false};
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> call_refs(scratch_);
    NestedSpans other_self(other_self_); // asked in the order the references are walked
    NestedSpans patterns(patterns_);     // and this one
    const auto modules = shadowed_imports(f.language);
    const auto names = nameable(f.language, rows);
    const bool lua = f.language == "lua" || f.language == "luau";
    // Whose facts say of each receiver that it may be a local.
    const bool marked = go || java || f.language == "scala";
    std::pmr::unordered_set<std::uint32_t> imported_at(scratch_);
    std::pmr::unordered_set<std::string_view> tables(scratch_); // `t` of `function t.go()`
    for (const RawDef* d : rows.kept) {
        if (lua && !ts_node_is_null(d->qualifier)) {
            tables.insert(parse::node_text(d->qualifier, source_));
        }
    }
    for (const auto& slot : order) {
        const RawRef& r = refs_[slot.index];
        const auto key = slot.span;
        // A write of a local stays until the bindings are read (drop_local_writes).
        const bool local = !r.also && !r.provided && hidden_.contains(key);
        const bool local_write = local && r.context == RefContext::write;
        // `const { load } = deps` at the top of a file: `load` is a definition, and a member read.
        const auto def = rows.by_name_span.find(key);
        const bool defined = def != rows.by_name_span.end() && !r.delegate &&
                             r.context != RefContext::association && // `factory :till`, of a Till
                             !(r.key && r.context == RefContext::read) &&
                             !named_by_a_type(rows.kept[def->second]->node);
        if (std::pair{key, r.also} == previous || defined || (local && !local_write)) {
            continue;
        }
        // `side` is the local, `len` a builtin, `fmt` a package; the one of `self.side` is a
        // member.
        const auto nothing = [&] {
            const auto text = parse::node_text(r.name, source_);
            return hidden_reads_.contains(key) || (names && !names->contains(text)) ||
                   (go && r.context == RefContext::read && modules.contains(text));
        };
        if (r.bare && nothing() && receiver_before(source_, r.name, syntax).text.empty()) {
            continue;
        }
        previous = {key, r.also};
        const auto at = ts_node_start_byte(r.name);
        while (skip != skips_.end() && skip->at.end <= at) {
            ++skip;
        }
        if (skip != skips_.end() && skip->at.begin <= at &&
            !(skip->unowned && !ts_node_is_null(r.owner))) {
            continue;
        }
        const auto selector =
            java && r.context == RefContext::read ? switches.receiver(r.name) : std::nullopt;
        if (selector && selector->text == JavaSwitches::kLocal) {
            continue;
        }
        const bool stated = r.context != RefContext::inherit && !ts_node_is_null(r.owner);
        const bool wanted =
            swift && r.context == RefContext::read && implicit_member(r.name, source_);
        const bool association = r.context == RefContext::association;
        const auto named =
            association ? associated_class(r.name, source_, r.many) : AssociatedClass{};
        if (association && named.name.empty()) {
            continue;
        }
        const auto receiver =
            selector      ? *selector
            : association ? Receiver{}
            : r.key       ? Receiver{.text = kObjectOfKey}
            : r.delegate  ? Receiver{.text = delegate_receiver(*r.delegate)}
            : wanted      ? Receiver{.text = kCaseLabel, .path = false}
            : kotlin && r.context == RefContext::read && bare_reference(r.name) ? Receiver{}
            : !r.receiver.empty() ? Receiver{.text = r.receiver}
            : stated ? stated_receiver(r.owner, source_, rust, r.context == RefContext::call)
            : kotlin || java
                ? jvm_receiver_before(source_, r.name, syntax, kotlin)
                : receiver_before(source_, r.name,
                                  r.context == RefContext::type ? type_syntax : syntax);
        // `N` of Rust's `fn f<const N: usize>()` is read as a value is. So is what a class of
        // ECMAScript extends: in `class Row<Base> extends Base {}` it is no parameter.
        const bool value = script && std::string_view(ts_node_type(r.name)) == "identifier";
        const bool names_a_type = r.context == RefContext::type ||
                                  (r.context == RefContext::inherit && !value) ||
                                  (rust && r.context == RefContext::read);
        if (names_a_type && receiver.text.empty() &&
            type_parameter(parse::node_text(r.name, source_), r.name)) {
            continue;
        }
        while (next_def < rows.kept.size() && ts_node_start_byte(rows.kept[next_def]->node) <= at) {
            stack.push_back(next_def++);
        }
        while (!stack.empty() && !contains(rows.ranges[stack.back()].bytes, r.name)) {
            stack.pop_back();
        }
        const auto owning = stack.empty() ? Owning{} : name_owning(rows, runs, stack.back(), at);
        const auto around = owning.row;
        const auto named_around = stack.empty() ? kNone : rows.own[around];
        const bool super = ruby && std::string_view(ts_node_type(r.name)) == "super";
        const auto class_around = [&] {
            const auto cls = std::ranges::find_if(stack.rbegin(), stack.rend(), [&](auto row) {
                return rows.kept[row]->kind == DefKind::class_;
            });
            return cls == stack.rend() ? std::string_view{}
                                       : parse::node_text(rows.kept[*cls]->name, source_);
        };
        // `class Async < self` is built on the class it is written in.
        const bool on_outer =
            ruby && r.context == RefContext::inherit && ts_node_type(r.name) == kSelf;
        const auto outer = on_outer && named_around != kNone ? f.defs.parent[named_around] : kNone;
        if (on_outer && outer == kNone) {
            continue;
        }
        const bool past_class = super || (python && receiver.text == "?" &&
                                          of_python_super(r.name, class_around(), source_));
        if (super && (stack.size() < 2 || named_around == kNone ||
                      rows.kept[around]->kind != DefKind::method ||
                      other_self.innermost(at, ts_node_end_byte(r.name)).value_or(Span{}).begin >
                          rows.ranges[stack[stack.size() - 2]].bytes.begin)) {
            continue; // no method of a class with a name: what it calls is not known
        }
        // `super(1)`: a constructor of the base, by no name of its own.
        const auto made = r.context == RefContext::call && !ruby
                              ? constructor_call(f.language, r.name, source_)
                              : ConstructorCall{};
        // `super` calls the method it is written in, of the class's next ancestor.
        const auto name = super      ? f.defs.name[named_around]
                          : on_outer ? f.defs.name[outer]
                          : ts_node_type(r.name) == kSigil
                              ? intern("sigil_" + std::string(parse::node_text(r.name, source_)))
                          : association       ? intern(named.name)
                          : made.name.empty() ? intern(parse::node_text(r.name, source_, r.cut))
                                              : intern(made.name);
        const auto range = place_of(made, r.name, source_, r.cut);
        if (script && receiver.text.empty() && modules.contains(f.str(name))) {
            imported_at.insert(at);
        }
        // `T::new()` in `fn f<T>()`: a receiver that names nothing.
        // `store.Find()` where a parameter `store` hides the module `store`: no module's.
        const auto spelled = spelled_at(receiver.text, source_, at);
        const auto span = (std::uint64_t{spelled} << 32U) | (spelled + receiver.text.size());
        const auto first = receiver.text.substr(0, receiver.text.find('.'));
        const bool of_value = r.context != RefContext::type && r.context != RefContext::inherit;
        const bool hides =
            (!script && modules.contains(receiver.text) && hidden_reads_.contains(span)) ||
            // `function f(api) { api.load() }` beside `import * as api`.
            (script && of_value && !first.empty() && modules.contains(first) &&
             !imported_at.contains(spelled)) ||
            // Nor is Lua's `d.names` the field of a table `d` somewhere.
            (lua && receiver.text != "self" &&
             (parameter_reads_.contains(span) ||
              (hidden_reads_.contains(span) && !tables.contains(receiver.text))));
        const bool unnamed_receiver = hides || type_parameter(receiver.text, r.name);
        const auto receiver_name =
            r.provided           ? intern(kProvided)
            : association        ? intern(named.path)
            : !made.name.empty() ? intern(made.receiver)
            : unnamed_receiver   ? intern("?" + std::string(receiver.text))
                                 : intern(past_class ? std::string_view{"super"} : receiver.text);
        // Where it is spelled, kept: a search for it reads a long line of calls once per call.
        const auto receiver_at = unnamed_receiver || r.delegate ? at : spelled;
        // A guarded base (`include M` in an arm of a class body) is the class's
        // around it; one in a method, or in a block whose `self` is another
        // (`Class.new { include M if x }`, `x.instance_eval { ... }`), is no class's.
        const bool base = r.guarded && r.context == RefContext::inherit;
        const bool in_method = base && !stack.empty() && !owns_members(rows.kept[around]->kind);
        const auto block = base && !stack.empty()
                               ? other_self.innermost(at, ts_node_end_byte(r.name))
                               : std::nullopt;
        const bool elsewhere = block && block->begin >= rows.ranges[around].bytes.begin;
        const bool owned = !stack.empty() && !r.unnamed && !r.singleton && !in_method && !elsewhere;
        // In a method, or outside any class, no singleton class is the one around;
        // nor in a block whose `self` is something else (`Class.new { extend M }`).
        const bool singleton =
            r.singleton && !stack.empty() && !elsewhere && owns_members(rows.kept[around]->kind);
        // There M is named, and that is all: no definition has it.
        const bool matched = r.context == RefContext::write &&
                             patterns.innermost(at, ts_node_end_byte(r.name)).has_value();
        const auto context = (r.unnamed || r.singleton) && elsewhere ? RefContext::constant
                             : matched                               ? RefContext::read
                                                                     : r.context;
        auto owner = owned ? owning.first : kNone;
        // Every type has what `impl<T> Shop for T` gives, and a `struct T` no more than another.
        // What stands around an `impl` is a module or a function, and neither has a base.
        if ((owner == kNone || rust) && r.context == RefContext::inherit &&
            !ts_node_is_null(r.owner) &&
            !type_parameter(parse::node_text(r.owner, source_), r.owner)) {
            const auto type = extended.of(r.owner, r.owner_more, rust ? named_around : kNone);
            owner = type == kNone ? owner : type;
        }
        const auto into = ruby && r.unnamed && context == RefContext::inherit
                              ? ruby_mixed_into(r.name, source_)
                              : TSNode{};
        const bool mixes = owned || singleton || !ts_node_is_null(into);
        const bool as_value =
            script && ((r.context == RefContext::inherit && script_base(r.name)) ||
                       (r.context == RefContext::read && checked.has(r.name)));
        const std::uint8_t mixin =
            ruby && mixes && r.context == RefContext::inherit
                ? ruby_mixin(r.name, source_, singleton)
            : script                           ? (as_value ? kBaseValue : std::uint8_t{0})
            : r.context == RefContext::inherit ? mixed_in(f.language, r.name)
            : r.context == RefContext::call    ? arguments_passed(f.language, r.name, source_)
            : context == RefContext::read && (kotlin || java) && behind_colons(source_, r.name)
                ? std::uint8_t{1}
            : python && (context == RefContext::read || context == RefContext::type)
                ? in_annotation(source_, r.name, context, postponed_)
            : context == RefContext::type ? own_block_mark(f.language, r.name, source_)
                                          : std::uint8_t{0};
        if (const auto on = r.provided ? decorated_by(r.name) : TSNode{}; !ts_node_is_null(on)) {
            const auto row = rows.by_node_span.find(span_key(on));
            owner = row == rows.by_node_span.end() ? owner : rows.emitted[row->second];
        }
        // The type a pattern says the receiver has, or what Ruby's `C.include(M)` changes.
        const bool csharp = f.language == "csharp";
        const auto written =
            csharp ? intern(csharp_ref_identity(r.name, r.owner, context, source_)) : StrRef{};
        const bool bound = !ts_node_is_null(r.type);
        const auto of = bound ? r.type : into;
        const bool bare_call =
            ruby && !super && r.context == RefContext::call && receiver.text.empty();
        const auto handed_on =
            r.delegate ? handed_through(f, *r.delegate, named_around) : std::string{};
        const auto receiver_type = bare_call ? intern(ruby_blocks_around(r.name, source_))
                                   : !handed_on.empty() ? intern(handed_on)
                                   : association        ? intern(association_name(r.name, source_))
                                   : script && receiver.made ? intern(kMade)
                                   : ts_node_is_null(of)     ? StrRef{}
                                                         : intern(parse::node_text(of, source_));
        // `Store` of `Store::open()`: before `::` no variable is looked up.
        const bool path_head =
            f.language == "cpp" && r.context == RefContext::type && receiver.text.empty() &&
            source_.substr(skip_fwd(source_, range.bytes.end, space)).starts_with("::");
        const auto count = owned ? owning.count : 1U;
        for (std::uint32_t i = 0; i < count; ++i) {
            f.refs.context.push_back(context);
            f.refs.name.push_back(name);
            if (csharp) {
                f.refs.csharp_identity.push_back(written);
            }
            rows.ref_nodes.push_back(r.name);
            rows.receivers_at.push_back(receiver_at);
            f.refs.range.push_back(range);
            f.refs.enclosing.push_back(owner + i);
            if (python && r.context == RefContext::call) {
                call_refs.emplace(key, static_cast<std::uint32_t>(f.refs.size() - 1));
            } else if (python && r.context == RefContext::read) {
                record_keyword_owner(f.refs, r.name, source_, call_refs);
            }
            if (counted && context == RefContext::call) {
                add_call(f.arity.edit(), static_cast<std::uint32_t>(f.refs.size() - 1), r.name);
            } else if (swift && context == RefContext::call) {
                add_labels(f, intern, r.name, source_);
            }
            f.refs.receiver.push_back(receiver_name);
            f.refs.receiver_is_path.push_back(
                receiver.path || path_head || !named.path.empty() ? 1 : 0);
            f.refs.receiver_type.push_back(receiver_type);
            f.refs.receiver_via.push_back(bound                ? TypeVia::type
                                          : !handed_on.empty() ? TypeVia::member_path
                                                               : TypeVia::none);
            // A singleton one (`extend M if x`) keeps it: the class around may not have it.
            // Any other use keeps it: what becomes of it is a macro's to say (Rust).
            f.refs.guarded.push_back(
                (r.guarded && (!base || owned || singleton)) || reassigned_.contains(key) ? 1 : 0);
            f.refs.mixin.push_back(mixin);
            if (marked && !hides && (hidden_.contains(span) || hidden_reads_.contains(span))) {
                rows.of_locals.push_back(static_cast<std::uint32_t>(f.refs.size() - 1));
            }
            if (local_write) {
                rows.local_writes.push_back(static_cast<std::uint32_t>(f.refs.size() - 1));
            }
        }
    }
}

void Collector::hide_untyped_locals(FileFacts& f, Interner& intern, const Rows& rows) const {
    // By name and scope: a file may have one name in each of its functions, and a use sees only
    // the scopes around it.
    using ByScope = std::unordered_map<std::uint32_t, std::vector<std::uint32_t>>;
    std::pmr::unordered_map<std::string, ByScope> bindings(scratch_);
    for (std::uint32_t b = 0; b < f.bindings.size() && !rows.of_locals.empty(); ++b) {
        bindings[std::string(f.str(f.bindings.name[b]))][f.bindings.scope[b]].push_back(b);
    }
    for (const auto r : rows.of_locals) {
        const std::string name(f.str(f.refs.receiver[r]));
        const auto of_name = bindings.find(name);
        const auto enclosing = f.refs.enclosing[r];
        const auto visible_in = [&](std::uint32_t scope) {
            const auto in = of_name->second.find(scope);
            return in != of_name->second.end() &&
                   f.binding_at(in->second, enclosing, f.refs.range[r].bytes.begin).visible;
        };
        bool visible = of_name != bindings.end() && visible_in(kNone);
        for (auto s = enclosing; of_name != bindings.end() && !visible && s != kNone;
             s = f.defs.parent[s]) {
            visible = visible_in(s);
        }
        if (!visible) {
            f.refs.receiver[r] = intern("?" + name);
        }
    }
}

void Collector::drop_local_writes(FileFacts& f, const Rows& rows) {
    if (rows.local_writes.empty()) {
        return;
    }
    // A keyword label is a read and its call a call: neither is dropped.
    auto drop = rows.local_writes.begin();
    keep_named_refs(f, [&](std::uint32_t r) {
        const bool dropped = drop != rows.local_writes.end() && *drop == r;
        drop += dropped ? 1 : 0;
        return !dropped;
    });
}

} // namespace ulsp::analysis::extract::detail
