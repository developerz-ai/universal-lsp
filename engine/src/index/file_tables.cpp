#include "index/file_tables.hpp"

#include "analysis/extract/code_words.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <functional>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::RefContext;

namespace {

template <class Map>
const FileTables::Rows& found(const Map& map, const typename Map::key_type& key,
                              const FileTables::Rows& none) {
    const auto it = map.find(key);
    return it == map.end() ? none : it->second;
}

} // namespace

std::optional<std::uint32_t> FileTables::statement(std::uint32_t begin, std::uint32_t end) {
    const auto& range = facts_.imports.range;
    if (!statements_) {
        statements_.emplace(range.size(), [&](std::uint32_t row) { return range[row].bytes; });
    }
    for (const auto row : statements_->at(begin)) {
        if (end <= range[row].bytes.end) {
            return row;
        }
    }
    return std::nullopt;
}

const FileTables::Rows& FileTables::imports_of(std::string_view name) {
    const auto& imports = facts_.imports;
    if (!imports_) {
        imports_.emplace();
        const auto add = [&](std::string_view word, std::uint32_t row) {
            Rows& rows = (*imports_)[word];
            if (rows.empty() || rows.back() != row) {
                rows.push_back(row);
            }
        };
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto at = imports.first_bound[i] + k;
                const auto bound = facts_.str(imports.bound_names[at]);
                add(bound, i);
                add(first_part(bound), i);
                if (at < imports.exported_names.size()) {
                    add(facts_.str(imports.exported_names[at]), i);
                }
            }
        }
    }
    return found(*imports_, name, none_);
}

FileTables::Rows FileTables::named_at(std::uint32_t at) {
    const auto& range = facts_.defs.name_range;
    if (!names_) {
        names_.emplace(range.size(), [&](std::uint32_t row) { return range[row].bytes; });
    }
    return names_->at(at);
}

const FileTables::Rows& FileTables::bindings(std::string_view name) {
    if (!bindings_) {
        bindings_.emplace();
        for (std::uint32_t i = 0; i < facts_.bindings.size(); ++i) {
            (*bindings_)[facts_.str(facts_.bindings.name[i])].push_back(i);
        }
    }
    return found(*bindings_, name, none_);
}

bool FileTables::declares(std::string_view name) {
    if (!declared_) {
        declared_.emplace();
        for (const auto* column : {&facts_.defs.name, &facts_.params.name, &facts_.bindings.name}) {
            for (const auto each : *column) {
                declared_->insert(facts_.str(each));
            }
        }
    }
    return declared_->contains(name);
}

bool FileTables::has_at_top(std::string_view name) {
    const auto& defs = facts_.defs;
    if (!at_top_) {
        at_top_.emplace();
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            const auto kind = defs.kind[d];
            if (defs.parent[d] == kNone &&
                (analysis::extract::callable(kind) || analysis::extract::holds_value(kind) ||
                 kind == DefKind::class_)) {
                at_top_->insert(facts_.str(defs.name[d]));
            }
        }
    }
    return at_top_->contains(name);
}

bool FileTables::nested_module(std::string_view name) {
    const auto& defs = facts_.defs;
    if (!modules_) {
        modules_.emplace();
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (defs.kind[d] == DefKind::module && defs.parent[d] != kNone) {
                modules_->insert(facts_.str(defs.name[d]));
            }
        }
    }
    return modules_->contains(name);
}

const FileTables::Rows& FileTables::bases(std::uint32_t def) {
    const auto& refs = facts_.refs;
    if (!bases_) {
        bases_.emplace();
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (refs.context[r] == RefContext::inherit) {
                (*bases_)[refs.enclosing[r]].push_back(r);
            }
        }
    }
    return found(*bases_, def, none_);
}

bool FileTables::loads(std::string_view name) {
    const auto known = loads_.find(name);
    return known != loads_.end()
               ? known->second
               : loads_.emplace(std::string(name), holds_module(text_, name)).first->second;
}

bool FileTables::given_in(std::uint32_t def, std::string_view spelled) {
    const auto [known, fresh] = given_.try_emplace({def, std::string(spelled)}, false);
    if (!fresh) {
        return known->second;
    }
    const auto span = facts_.defs.range[def].bytes;
    const auto body = text_.substr(span.begin, span.end - span.begin);
    for (auto at = body.find(spelled); at != std::string_view::npos;
         at = body.find(spelled, at + 1)) {
        const auto rest = body.substr(at + spelled.size());
        const auto next = rest.find_first_not_of(" \t");
        if (next != std::string_view::npos && !analysis::extract::name_byte(rest.front()) &&
            (rest[next] == ':' || (rest[next] == '=' && !rest.substr(next).starts_with("==")))) {
            return known->second = true;
        }
    }
    return false;
}

} // namespace ulsp::indexer
