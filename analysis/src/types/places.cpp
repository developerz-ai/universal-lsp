#include "places.hpp"

#include "analysis/extract/type_hints.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>

namespace ulsp::analysis::types {
namespace {

using extract::kNone;
using extract::RefContext;

/// More are not listed: a hint is stored for each type and path of the file.
constexpr std::size_t kMostPlaces = 16;

std::string_view first_name(std::string_view path, bool csharp) {
    return path.substr(0, path.find_first_of(csharp ? ".`" : "."));
}

/// `Out` of `Out.run`, a member that an extension of `Out` declares: nothing around it says so.
std::string_view extended(const extract::FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    const auto whole = facts.str(defs.qualified_name[def]);
    const auto name = facts.str(defs.name[def]);
    if (defs.parent[def] != kNone || whole.size() <= name.size() + 1 || !whole.ends_with(name)) {
        return {};
    }
    return whole.substr(0, whole.size() - name.size() - 1);
}

} // namespace

Places::Places(const extract::FileFacts& facts, const Hidden& hidden) : facts_(facts) {
    find_places();
    if (!places_.empty()) {
        find_words(hidden);
    }
}

void Places::find_places() {
    const auto& defs = facts_.defs;
    const auto& refs = facts_.refs;
    std::vector<bool> own(defs.size(), false);
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        // Not the function that makes an `object : Base {}`: what it writes is looked up as its
        // class's names are (InheritedTypes::named).
        const auto around = refs.enclosing[r];
        if (refs.context[r] == RefContext::inherit && around != kNone &&
            extract::names_type(defs.kind[around])) {
            own[around] = true;
        }
    }
    const bool csharp = facts_.language == "csharp";
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (extract::names_type(defs.kind[d]) && defs.parent[d] != kNone) {
            own[defs.parent[d]] = true;
        }
        own[d] = own[d] || (csharp && defs.kind[d] == extract::DefKind::module);
    }
    const bool swift = facts_.language == "swift";
    StringMap<std::uint32_t> extensions; // the first member that says each
    bool any = false;
    places_.resize(defs.size(), 0);
    for (std::uint32_t d = 0; d < defs.size(); ++d) { // a parent stands before its children
        const auto parent = defs.parent[d];
        if (own[d]) {
            places_[d] = d + 1;
        } else if (const auto of = swift ? extended(facts_, d) : std::string_view{}; !of.empty()) {
            places_[d] = extensions.try_emplace(std::string(of), d + 1).first->second;
        } else {
            places_[d] = parent == kNone ? 0 : places_[parent];
        }
        any = any || places_[d] != 0;
    }
    if (!any) {
        places_.clear();
    }
}

void Places::find_words(const Hidden& hidden) {
    const auto& refs = facts_.refs;
    const bool csharp = facts_.language == "csharp";
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto receiver = facts_.str(refs.receiver[r]);
        if (receiver.empty() && hidden(refs.range[r].bytes.begin, facts_.str(refs.name[r]))) {
            continue;
        }
        // What a class inherits is not seen in its own head (Lookup::named_base); Swift's is.
        const auto around = refs.enclosing[r];
        const bool head =
            refs.context[r] == RefContext::inherit && around != kNone && facts_.language != "swift";
        const auto key = csharp && !refs.csharp_identity.empty()
                             ? facts_.str(refs.csharp_identity[r])
                             : std::string_view{};
        const auto spelling =
            key.empty() ? (receiver.empty() ? facts_.str(refs.name[r]) : receiver) : key;
        written(first_name(spelling, csharp), place(head ? facts_.defs.parent[around] : around));
    }
    if (csharp) {
        const auto& imports = facts_.imports;
        const auto& defs = facts_.defs;
        std::vector<std::uint32_t> open;
        std::uint32_t next = 0;
        for (std::size_t i = 0; i < imports.size(); ++i) {
            const auto at = imports.range[i].bytes.begin;
            for (; next < defs.size() && defs.range[next].bytes.begin <= at; ++next) {
                if (defs.kind[next] == extract::DefKind::module) {
                    open.push_back(next);
                }
            }
            while (!open.empty() && defs.range[open.back()].bytes.end <= at) {
                open.pop_back();
            }
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                written(facts_.str(imports.bound_names[imports.first_bound[i] + k]),
                        open.empty() ? 0 : place(open.back()));
            }
        }
    }
    // An object of a class has its type, and nothing writes the name: `this`.
    const auto& defs = facts_.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto parent = defs.parent[d];
        if (extract::names_type(defs.kind[d]) &&
            (parent == kNone || defs.kind[parent] == extract::DefKind::module)) {
            written(facts_.str(defs.name[d]), place(parent));
        }
    }
}

void Places::written(std::string_view word, std::uint32_t here) {
    if (word.empty()) {
        return;
    }
    auto found = words_.find(word);
    if (found == words_.end()) {
        found = words_.emplace(std::string(word), std::vector<std::uint32_t>{}).first;
    }
    auto& at = found->second;
    const auto next = std::ranges::lower_bound(at, here);
    if (at.size() <= kMostPlaces && (next == at.end() || *next != here)) {
        at.insert(next, here);
    }
}

std::uint32_t Places::place(std::uint32_t def) const {
    return def == kNone ? 0 : places_[def];
}

std::string Places::seen_from(std::uint32_t at, std::string hint) const {
    if (places_.empty() || hint.empty() || hint == extract::kUndecided ||
        hint == extract::kSelfType) {
        return hint;
    }
    std::string out;
    mark(place(at), hint, out);
    return out;
}

void Places::mark(std::uint32_t here, std::string_view hint, std::string& out) const {
    const auto end = extract::first_step(hint);
    const auto [type, argument] = extract::wrapped(hint.substr(0, end));
    // `make()` is a callee, `[]` no name, and `file:` and `local:` say it already.
    const auto name = first_name(type, facts_.language == "csharp");
    if (!name.empty() && name.find_first_of("([:") == std::string_view::npos) {
        // One that nobody writes here is the library's, by the plugin's rules: no class's.
        constexpr std::array<std::uint32_t, 1> kFile{0};
        const auto found = words_.find(name);
        const std::span<const std::uint32_t> at =
            found == words_.end() ? std::span<const std::uint32_t>(kFile) : found->second;
        if (at.size() > kMostPlaces) {
            out += extract::kWrittenIn;
            out += extract::kManyPlaces;
            out += ':';
        } else if (at.size() != 1 || at.front() != here) {
            out += extract::kWrittenIn;
            // Prefer this C# use's scope while retaining every competing written place.
            const bool current =
                facts_.language == "csharp" && std::ranges::find(at, here) != at.end();
            if (current) {
                out += std::to_string(here);
            }
            bool emitted = current;
            for (std::size_t i = 0; i < at.size(); ++i) {
                if (current && at[i] == here) {
                    continue;
                }
                if (emitted) {
                    out += extract::kNextPlace;
                }
                out += std::to_string(at[i]);
                emitted = true;
            }
            out += ':';
        }
    }
    out += type;
    if (!argument.empty()) {
        out += '<';
        mark(here, argument, out);
        out += '>';
    }
    steps(hint.substr(end), out);
}

void Places::steps(std::string_view path, std::string& out) const {
    // `store~IStore`: the type where the class has no such member. The resolver has come to the
    // class by then, and is no longer where the hint is read: this one always says its place.
    for (auto at = path.find('~'); at != std::string_view::npos; at = path.find('~')) {
        out += path.substr(0, at + 1);
        path.remove_prefix(at + 1);
        auto type = path.substr(0, extract::first_step(path));
        const auto size = type.size();
        if (facts_.language == "csharp" && type.ends_with("`0") && type.find('`') == size - 2 &&
            type.find_first_of(".:") == std::string_view::npos) {
            type.remove_suffix(2);
        }
        if (!type.empty() && type != extract::kClassItself) {
            mark(kNone, type, out);
            path.remove_prefix(size);
        }
    }
    out += path;
}

std::string counted_from(const extract::FileFacts& facts, std::uint32_t in, std::string hint) {
    const std::int64_t name =
        in == extract::kNone ? 0 : std::int64_t{facts.defs.name_range[in].bytes.begin};
    for (auto at = hint.find(extract::kInPlace); at != std::string::npos;) {
        const auto place = extract::in_place(std::string_view(hint).substr(at));
        const auto end = hint.find(':', hint.find(':', at) + 1);
        const auto digits = std::to_string(place.length).size() + 1;
        const auto said = extract::spelled_in_place(place.from - name, place.length);
        hint.replace(at, end + digits - at, said);
        at = hint.find(extract::kInPlace, at + said.size());
    }
    return hint;
}

} // namespace ulsp::analysis::types
