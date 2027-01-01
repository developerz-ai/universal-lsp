// Languages where a bare name is a call on `self` and a class body is code
// that runs (Ruby): instance variables, readers, class methods, constants.
#include "../extract/ruby_examples.hpp"
#include "analysis/extract/csharp_type_identity.hpp"
#include "generator.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

namespace ulsp::analysis::types::detail {
namespace {

bool listed(const std::vector<std::string>& names, std::string_view name) {
    return std::ranges::find(names, name) != names.end();
}

} // namespace

TermId Generator::member_slot(Sym klass, std::string_view name, bool is_static) {
    auto& info = solver_.klass(klass);
    auto& slots = is_static ? info.statics : info.members;
    const auto member = store_.intern(name);
    const auto [it, fresh] = slots.emplace(member, kNoId);
    if (fresh) {
        it->second = open_slot();
        solver_.doubts().open_member(it->second, klass, member);
    }
    return it->second;
}

TermId Generator::own_variable(TSNode n) {
    const Term self = self_.empty() ? Term{} : store_.term(self_.back());
    if (self.kind != TermKind::nominal && self.kind != TermKind::statics) {
        return kNoId;
    }
    return member_slot(solver_.real(self.name), text(n), self.kind == TermKind::statics);
}

TermId Generator::constant(TSNode n) {
    auto name = text(n);
    const bool absolute = !rules_.nested_types.empty() && name.starts_with(rules_.nested_types);
    if (absolute) {
        name.remove_prefix(rules_.nested_types.size());
    }
    if (const auto type = declared_constant(name, absolute, runs_at(n)); type != kNoId) {
        site(n, SiteKind::name, type);
        return type;
    }
    if (const auto* b = lookup(name); b != nullptr) {
        site(n, SiteKind::name, b->type);
        return b->type;
    }
    return solver_.foreign_class(absolute ? store_.intern(text(n))
                                          : store_.name_in(name, nesting_));
}

TermId Generator::self_call(TSNode at, std::span<const TermId> args) {
    const auto name = text(at);
    if (listed(rules_.never, name) && !own_never_.contains(name)) {
        return store_.prim(kNever);
    }
    if (name == extract::detail::kDescribedClass) {
        if (const auto type = extract::detail::described_by(at, source_); !ts_node_is_null(type)) {
            return constant(type);
        }
    }
    if (self_.empty()) {
        return store_.external(store_.intern(name)); // a script's own method, or another file's
    }
    const auto self = self_.back();
    if (self == store_.unknown()) {
        return self;
    }
    const auto out = store_.fresh_var(0);
    if (name == rules_.constructor && store_.term(self).kind == TermKind::statics) {
        solver_.called_on(
            solver_.add_call(self, {}, out, why(at, "new"), ConstraintKind::construct), self);
        return out;
    }
    const auto member = store_.fresh_var(0);
    solver_.add_read(self, store_.intern(name), member, why(at, "member"));
    solver_.called_on(solver_.add_call(member, args, out, why(at, "call")), self);
    site(at, SiteKind::name, out);
    return out;
}

TermId Generator::message(TSNode n, const NodeRule& r, int depth) {
    const auto callee = field(n, r.property);
    const auto receiver = field(n, r.object);
    const auto arguments = field(n, r.arguments);
    const auto object = ts_node_is_null(receiver) ? kNoId : expr(receiver, depth + 1);
    const auto passed = named(arguments);
    std::vector<TermId> args(passed.size());
    std::ranges::transform(passed, args.begin(), [&](TSNode a) { return expr(a, depth + 1); });
    const bool rebound =
        !ts_node_is_null(callee) && listed(rules_.rebinds_self, text(callee)) && !self_.empty();
    if (rebound) {
        self_.push_back(store_.unknown());
    }
    for (const auto c : named(n)) { // a block
        if (!ts_node_eq(c, callee) && !ts_node_eq(c, receiver) && !ts_node_eq(c, arguments)) {
            visit(c, depth + 1);
        }
    }
    if (rebound) {
        self_.pop_back();
    }
    if (const auto made = provided_.asked_for(passed); made != kNoId) {
        return made;
    }
    const auto* cr = rule(callee);
    if (object == kNoId) {
        const bool method = cr != nullptr && cr->role == Role::identifier && !cr->constant;
        return method ? self_call(callee, args) : store_.unknown();
    }
    if (ts_node_is_null(callee)) {
        return store_.unknown(); // `f.(x)`
    }
    const auto name = text(callee);
    if (name == rules_.constructor) {
        site(callee, SiteKind::receiver, object);
        const auto out = store_.fresh_var(0);
        solver_.called_on(
            solver_.add_call(object, {}, out, why(n, "new"), ConstraintKind::construct), object);
        return out;
    }
    const auto out = store_.fresh_var(0);
    const bool gives_object = args.empty() && listed(rules_.returns_receiver, name);
    // `x&.to_s` never sends to nil, and gives nil where `x` is; `x.to_s` may
    // send to nil (FileTypes::null_answers).
    const bool skipped = optional(n, r);
    const auto on = skipped ? narrowed(object, Narrow::present, n, "member.optional") : object;
    const auto member = read_member(on, callee, n, false, gives_object);
    solver_.called_on(solver_.add_call(member, args, out, why(n, "call")), on);
    if (!skipped) {
        return out;
    }
    const auto result = store_.fresh_var(0);
    solver_.narrow(object, Narrow::through, result, why(n, "member.optional"), out);
    return result;
}

// ---- class bodies -----------------------------------------------------------

void Generator::open_class(TSNode n, const NodeRule& r, int depth) {
    const auto sym = declare_class(n, r);
    (void)solver_.klass(sym);
    site(field(n, r.name), SiteKind::name, store_.statics(sym));
    // The superclass is read where the class statement is, before its body opens.
    for (const auto c : r.extends.empty() ? std::vector<TSNode>{} : named(n)) {
        if (ts_node_type(c) != r.extends || named(c).empty()) {
            continue;
        }
        const auto above = declared_constant(text(named(c).front()), false, runs_at(c));
        if (above == kNoId) {
            solver_.klass(sym).superclass_elsewhere = true; // another file's
            continue;
        }
        if (const Term t = store_.term(above); t.kind != TermKind::statics) {
            solver_.klass(sym).superclass_unknown = true; // `Alias = Base`: a value, solved later
        } else if (t.name != sym) {
            solver_.klass(sym).superclass = t.name;
        }
    }
    push_scope({});
    scopes_.back().isolated = r.isolated;
    owners_.emplace_back(store_.name(sym));
    const auto outer = std::pair{nesting_, place_};
    if (r.mixin) {
        nesting_ = sym;
        place_ = store_.place(sym);
    }
    const auto self = solver_.self_type(sym);
    bodies_.push_back({.klass = sym, .self = r.mixin ? store_.unknown() : store_.nominal(self)});
    self_.push_back(store_.statics(self));
    for (const auto m : named(field(n, r.body))) {
        open_member(m, false, depth + 1);
    }
    self_.pop_back();
    bodies_.pop_back();
    std::tie(nesting_, place_) = outer;
    owners_.pop_back();
    pop_scope();
}

void Generator::open_member(TSNode m, bool is_static, int depth) {
    if (too_deep(depth) || cancelled()) { // `class << self` in itself, `private(private(...))`
        incomplete_ = true;
        return;
    }
    const auto* r = rule(m);
    const auto body = bodies_.back();
    if (r != nullptr && r->role == Role::function && !ts_node_is_null(field(m, r->name))) {
        const auto on = field(m, r->object); // `def self.build`
        const auto* o = rule(on);
        if (!ts_node_is_null(on) && (o == nullptr || o->role != Role::self)) {
            unowned_method(m, *r, depth);
            return;
        }
        open_method(m, *r, is_static || !ts_node_is_null(on), depth);
        return;
    }
    if (r != nullptr && r->role == Role::class_ && r->name.empty()) {
        const auto* o = rule(field(m, r->object)); // `class << self`
        if (o != nullptr && o->role == Role::self) {
            for (const auto c : named(field(m, r->body))) {
                open_member(c, true, depth + 1);
            }
            return;
        }
    }
    if (r != nullptr && r->role == Role::field) { // `alias size count`
        write(member_slot(body.klass, text(field(m, r->name)), is_static), store_.unknown(), m,
              "class.alias");
        return;
    }
    if (r != nullptr && r->role == Role::call && ts_node_is_null(field(m, r->object))) {
        const auto callee = text(field(m, r->property));
        const auto args = named(field(m, r->arguments));
        if (listed(rules_.visibility_calls, callee)) {
            for (const auto a : args) {
                open_member(a, is_static, depth + 1);
            }
            return;
        }
        const auto attribute = std::ranges::find(rules_.attributes, callee, &AttributeRule::call);
        if (attribute != rules_.attributes.end()) {
            for (const auto a : args) {
                attribute_member(a, *attribute, body.klass, is_static);
            }
            visit(m, depth); // `define_method(:f) { ... }`
            return;
        }
        // `extend Factory`, `class << self; include Factory; end`: the class
        // itself may have Factory's `new` (ClassInfo::singleton_elsewhere).
        const auto names_type = [&](TSNode a) {
            const auto* ar = rule(a);
            return ar != nullptr && ar->role == Role::identifier && ar->constant;
        };
        if ((is_static || !listed(rules_.ancestor_calls, callee)) &&
            std::ranges::any_of(args, names_type)) {
            solver_.klass(body.klass).singleton_elsewhere = true;
        }
    }
    visit(m, depth);
}

void Generator::open_method(TSNode m, const NodeRule& r, bool is_static, int depth) {
    const auto body = bodies_.back();
    const auto name = field(m, r.name);
    self_.push_back(is_static ? store_.statics(solver_.self_type(body.klass)) : body.self);
    TermId result = kNoId;
    const auto f = function(m, r, kNoId, depth, &result);
    self_.pop_back();
    write(member_slot(body.klass, text(name), is_static), f, name, "class.method");
    site(name, SiteKind::name, f);
    site(name, SiteKind::def_type, result);
}

void Generator::unowned_method(TSNode n, const NodeRule& r, int depth) {
    // Inside an `if`, a block, a call that is given the method: whose it is
    // and whether it stays as written is not known.
    const auto name = field(n, r.name);
    if (!bodies_.empty()) {
        for (const bool is_static : {false, true}) {
            write(member_slot(bodies_.back().klass, text(name), is_static), store_.unknown(), name,
                  "class.method");
        }
    }
    const bool script = bodies_.empty() && self_.empty();
    if (!script) {
        self_.push_back(store_.unknown());
    }
    TermId result = kNoId;
    const auto f = function(n, r, kNoId, depth, &result);
    if (!script) {
        self_.pop_back();
    }
    site(name, SiteKind::name, f);
    if (script) {
        site(name, SiteKind::def_type, result);
    }
}

void Generator::attribute_member(TSNode symbol, const AttributeRule& r, Sym klass, bool is_static) {
    auto name = text(symbol);
    if (!name.starts_with(':')) {
        return; // `attr_reader(*NAMES)`
    }
    name.remove_prefix(1);
    const auto variable = member_slot(klass, r.prefix + std::string(name), is_static);
    if (r.writes) {
        write(variable, store_.unknown(), symbol, "class.attribute");
    }
    if (r.reads) {
        write(member_slot(klass, name, is_static), store_.function({}, variable), symbol,
              "class.attribute");
        site(symbol, SiteKind::def_type, variable);
        sites_.back().span.begin += 1; // the method's name: the symbol's, past its colon
    }
}

// ---- types named by their path ----------------------------------------------

Runs Generator::runs_at(TSNode n) const {
    if (fns_.empty()) {
        return {.from = ts_node_start_byte(n), .to = ts_node_start_byte(n)};
    }
    return {.from = fns_.back().defined_at, .to = UINT32_MAX};
}

TermId Generator::declared_constant(std::string_view name, bool absolute, Runs when) {
    if (rules_.nested_types.empty()) {
        return kNoId;
    }
    if (name.starts_with(rules_.nested_types)) {
        name.remove_prefix(rules_.nested_types.size());
        absolute = true;
    }
    // The paths it may name, innermost first; at a point, the first declared by then.
    std::vector<std::string> paths;
    for (auto i = absolute ? 0 : owners_.size(); i-- > 0;) {
        paths.push_back(owners_[i] + rules_.nested_types + std::string(name));
    }
    paths.emplace_back(name);
    const auto named_at = [&](std::uint32_t point) {
        for (std::size_t i = 0; i < paths.size(); ++i) {
            const auto from = declared_from_.find(paths[i]);
            if (from != declared_from_.end() && from->second <= point) {
                return i;
            }
        }
        return paths.size();
    };
    // Declarations only add names: the same answer first and last is the
    // answer throughout. Where none of this file answers yet, a forward
    // reference as everywhere, the one declared later is the only one.
    const auto meant = named_at(when.to);
    const auto first = named_at(when.from);
    if (first != paths.size() && first != meant) {
        return store_.unknown(); // `::Base` before `M::Base` is declared, `M::Base` after
    }
    // Ruby looks in the class's ancestors after its nesting and before the
    // top level: where the nesting does not answer, the ancestor's may
    // (`M::Item` in a class that includes M). Which constants an ancestor
    // holds, another file may say: the resolver, which sees them, decides
    // (Lookup::chain, Lookup::qualified). Where this file declares one only
    // after the method, which is meant depends on when it runs: unknown.
    if (!absolute && !owners_.empty() && with_ancestors_.contains(owners_.back()) &&
        first + 1 >= paths.size()) {
        if (first != meant) {
            return store_.unknown(); // an ancestor's before this file declares one, that after
        }
        return kNoId; // another file's, as the resolver finds it: ancestors before the top level
    }
    if (meant == paths.size()) {
        return kNoId;
    }
    if (const auto it = constants_.find(paths[meant]); it != constants_.end()) {
        return it->second; // assigned: the class of that name is one of its values
    }
    const auto it = declared_types_.find(paths[meant]);
    return it == declared_types_.end() ? kNoId : store_.statics(it->second);
}

std::string Generator::type_path(std::string_view name, std::string_view owner) const {
    if (name.starts_with(rules_.nested_types)) {
        return std::string(name.substr(rules_.nested_types.size()));
    }
    std::string path(owner);
    path += owner.empty() ? "" : rules_.nested_types;
    path += name;
    return path;
}

bool Generator::adds_ancestor(TSNode body) {
    if (rules_.ancestor_calls.empty()) {
        return false;
    }
    // Anywhere the body itself runs (`include M if x`, in an `if`), never in a
    // method, class or module it declares.
    std::vector<TSNode> pending = named(body);
    while (!pending.empty() && !cancelled()) {
        const auto m = pending.back();
        pending.pop_back();
        const auto* r = rule(m);
        if (r != nullptr && (r->role == Role::function || r->role == Role::class_)) {
            continue;
        }
        if (r != nullptr && r->role == Role::call && ts_node_is_null(field(m, r->object)) &&
            listed(rules_.ancestor_calls, text(field(m, r->property)))) {
            return true;
        }
        const auto inner = named(m);
        pending.insert(pending.end(), inner.begin(), inner.end());
    }
    return false;
}

void Generator::first_declared(const std::string& path, std::uint32_t from) {
    const auto [it, fresh] = declared_from_.emplace(path, from);
    if (!fresh) {
        it->second = std::min(it->second, from);
    }
}

void Generator::find_declared_types(TSNode root) {
    struct Place {
        TSNode node;
        std::string owner;
        int types = 0; // around it
    };

    std::vector<Place> pending{{.node = root, .owner = {}}};
    while (!pending.empty() && !cancelled()) {
        auto [n, owner, types] = std::move(pending.back());
        pending.pop_back();
        const auto* r = rule(n);
        if (r != nullptr && r->role == Role::function) {
            if (const auto name = text(field(n, r->name)); listed(rules_.never, name)) {
                own_never_.insert_or_assign(std::string(name), true);
            }
            continue; // a local class is no other scope's
        }
        if (r != nullptr && r->role == Role::class_ && !r->name.empty()) {
            if (const auto name = field(n, r->name); !ts_node_is_null(name)) {
                if (++types > kMaxNodeDepth) { // no deeper than the walk: each path holds the last
                    incomplete_ = true;
                    continue;
                }
                const bool csharp = rules_.style == Style::csharp;
                owner =
                    csharp ? extract::csharp_declaration(n, source_) : type_path(text(name), owner);
                if (const auto [entry, inserted] =
                        declared_types_.emplace(owner, store_.intern(owner));
                    csharp && !inserted) {
                    entry->second = store_.scoped_name(owner, ts_node_start_byte(root));
                }
                auto from = ts_node_end_byte(name);
                for (const auto c : r->extends.empty() ? std::vector<TSNode>{} : named(n)) {
                    if (ts_node_type(c) == r->extends) {
                        from = std::max(from, ts_node_end_byte(c));
                        with_ancestors_.insert_or_assign(owner, true);
                    }
                }
                first_declared(owner, from);
                if (adds_ancestor(field(n, r->body))) {
                    with_ancestors_.insert_or_assign(owner, true);
                }
            }
        }
        if (const auto name = factory_class(n); !ts_node_is_null(name)) {
            const auto path = type_path(text(name), owner);
            declared_types_.emplace(path, store_.intern(path));
            first_declared(path, ts_node_end_byte(n));
        } else if (r != nullptr && r->role == Role::binding) {
            const auto target = field(n, r->name);
            if (const auto* tr = rule(target); tr != nullptr && tr->constant) {
                const auto path = type_path(text(target), owner);
                if (!constants_.contains(path)) {
                    constants_.emplace(path, open_slot());
                }
                first_declared(path, ts_node_end_byte(n));
            }
        }
        for (const auto c : named(n)) {
            pending.push_back({.node = c, .owner = owner, .types = types});
        }
    }
    for (const auto& [path, slot] : constants_) {
        if (const auto it = declared_types_.find(path); it != declared_types_.end()) {
            write(slot, store_.statics(it->second), root, "class");
        }
    }
}

TSNode Generator::factory_class(TSNode n) const {
    const auto* r = rules_.class_factories.empty() ? nullptr : rule(n);
    if (r == nullptr || r->role != Role::binding) {
        return {};
    }
    const auto name = field(n, r->name);
    const auto value = field(n, r->value);
    const auto* nr = rule(name);
    const auto* vr = rule(value);
    if (nr == nullptr || !nr->constant || vr == nullptr || vr->role != Role::call) {
        return {};
    }
    auto base = text(field(value, vr->object));
    if (base.starts_with(rules_.nested_types)) {
        base.remove_prefix(rules_.nested_types.size()); // `::Struct.new`
    }
    const auto factory = std::string(base) + "." + std::string(text(field(value, vr->property)));
    return listed(rules_.class_factories, factory) ? name : TSNode{};
}

} // namespace ulsp::analysis::types::detail
