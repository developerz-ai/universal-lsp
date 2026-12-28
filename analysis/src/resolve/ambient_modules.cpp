#include "ambient_modules.hpp"

#include "closed_sets.hpp"
#include "records.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

std::string_view AmbientModules::alias(std::uint32_t row) const {
    constexpr std::string_view written = "namespace "; // extract/collector_imports.cpp
    const auto spec = lookup_.facts_.str(lookup_.facts_.imports.spec[row]);
    return spec.starts_with(written) ? spec.substr(written.size()) : std::string_view{};
}

Outcome AmbientModules::through(std::string_view path, std::string_view name, RefContext context,
                                std::uint32_t enclosing) {
    if (lookup_.walks_ >= Lookup::kMaxWalks) {
        return {}; // `import A = B; import B = A;`
    }
    ++lookup_.walks_;
    auto o = path.empty() ? lookup_.by_name(name, context, enclosing)
                          : lookup_.member(path, false, name, context, enclosing, {});
    --lookup_.walks_;
    return o;
}

Outcome AmbientModules::declared(std::string_view path, std::string_view name, RefContext context) {
    auto& ws = lookup_.ws_;
    const auto& self = lookup_.self_;
    lookup_.consult(name);
    const auto whole = ws.strings.find(std::string(path).append(self.module_sep).append(name));
    if (!whole) {
        return {};
    }
    std::vector<SymRef> found;
    for (const auto& e : ws.names.by_qname(*whole)) {
        ++ws.candidates_examined;
        if ((!path.starts_with('.') || e.ref.file == lookup_.file_) && // elsewhere another file's
            e.family == self.family && accepts(context, e.kind) &&
            ws.records[e.ref.file].surface().ambient_module(e.ref.def) != extract::kNone) {
            found.push_back(e.ref);
        }
    }
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    ClosedSets(lookup_).of_places(o);
    return o;
}

Outcome AmbientModules::named(std::uint32_t row, Sid bound, RefContext context,
                              std::uint32_t enclosing) {
    if (lookup_.self_.unseen_names != extract::UnseenNames::es_module) {
        return {};
    }
    if (const auto path = alias(row); !path.empty()) {
        const auto dot = path.rfind('.');
        return dot == std::string_view::npos
                   ? through({}, path, context, enclosing)
                   : through(path.substr(0, dot), path.substr(dot + 1), context, enclosing);
    }
    const auto item = exported_name(lookup_.self_, row, bound);
    if (item == extract::kWholeModule) {
        return {};
    }
    auto o = declared(lookup_.facts_.str(lookup_.facts_.imports.spec[row]),
                      item.empty() ? lookup_.ws_.strings.str(bound) : item, context);
    if (takes_default(lookup_.facts_, row, item)) {
        o.demote(); // which one the block exports is not told: one called so, most likely
    }
    return o;
}

Outcome AmbientModules::member(std::uint32_t row, Sid bound, std::string_view name,
                               RefContext context, std::uint32_t enclosing) {
    if (lookup_.self_.unseen_names != extract::UnseenNames::es_module) {
        return {};
    }
    if (const auto path = alias(row); !path.empty()) {
        return through(path, name, context, enclosing);
    }
    const auto item = exported_name(lookup_.self_, row, bound);
    if (item == extract::kWholeModule) {
        return declared(lookup_.facts_.str(lookup_.facts_.imports.spec[row]), name, context);
    }
    const auto owner = named(row, bound, RefContext::type, enclosing);
    if (!owner.found()) {
        return lookup_.held_member(named(row, bound, RefContext::read, enclosing), name, context);
    }
    std::vector<SymRef> members;
    for (const auto type : owner.targets) {
        const auto found = lookup_.member_of(type, name, context, 0);
        members.insert(members.end(), found.begin(), found.end());
    }
    auto o = Outcome::of(std::move(members), Provenance::resolved);
    ClosedSets(lookup_).of_path(o);
    if (takes_default(lookup_.facts_, row, item)) {
        o.demote(); // of a guess (named()), and not where many files open one namespace
    }
    return o;
}

} // namespace ulsp::analysis::resolve
