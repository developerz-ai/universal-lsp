#include "analysis/resolve/facts_source.hpp"

#include "analysis/extract/python_names.hpp"
#include "autoload.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "file_record.hpp"
#include "member_writes.hpp"
#include "outcome.hpp"
#include "qualified_names.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

class InMemory final : public FactsSource {
public:
    explicit InMemory(std::shared_ptr<const extract::FileFacts> facts) : facts_(std::move(facts)) {}

    const extract::FileFacts& surface() const override { return *facts_; }

    std::shared_ptr<const extract::FileFacts> full() const override { return facts_; }

private:
    std::shared_ptr<const extract::FileFacts> facts_;
};

template <class T>
void keep_rows(std::vector<T>& column, const std::vector<std::uint32_t>& rows) {
    std::vector<T> kept;
    kept.reserve(rows.size());
    for (const auto row : rows) {
        kept.push_back(column[row]);
    }
    column = std::move(kept);
}

} // namespace

void reduce_to_surface(extract::FileFacts& f) {
    auto& r = f.refs;
    std::vector<std::uint32_t> kept;
    for (std::uint32_t k = 0; k < r.size(); ++k) {
        if (r.context[k] == extract::RefContext::inherit || writes_member(f, k)) {
            kept.push_back(k);
        }
    }
    keep_rows(r.context, kept);
    keep_rows(r.name, kept);
    keep_rows(r.range, kept);
    keep_rows(r.enclosing, kept);
    keep_rows(r.receiver, kept);
    keep_rows(r.receiver_is_path, kept);
    keep_rows(r.receiver_type, kept);
    keep_rows(r.receiver_via, kept);
    keep_rows(r.guarded, kept);
    keep_rows(r.mixin, kept);
    if (!r.csharp_identity.empty()) {
        keep_rows(r.csharp_identity, kept);
    }
    // Their rows index the references just dropped.
    r.keyword_labels = {};
    r.keyword_calls = {};
    if (f.cpp.allocated()) {
        auto& cpp = f.cpp.edit();
        cpp.argument_call = {};
        cpp.argument_type = {};
        cpp.given = {};
    }
    if (f.arity.allocated()) {
        f.arity.edit().call = {};
        f.arity.edit().passed = {};
    }
    f.defs.doc = {}; // text to show, no part of any lookup (shifted_facts.cpp)
    kept.clear();
    for (std::uint32_t k = 0; k < f.literals.size(); ++k) {
        if (const auto label = f.str(f.literals.label[k]);
            Autoload::sets(label) || extract::says_of_a_module(label)) {
            kept.push_back(k);
        }
    }
    keep_rows(f.literals.label, kept);
    keep_rows(f.literals.value, kept);
    keep_rows(f.literals.range, kept);
    f.code_spans = {};
}

bool sets_autoload(const extract::FileFacts& facts) {
    return !Autoload::settings_of(facts).empty();
}

bool found_by_no_name(const extract::FileFacts& facts) {
    const auto& defs = facts.defs;
    const auto any_def = [&](const auto& has) {
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (has(d)) {
                return true;
            }
        }
        return false;
    };
    const auto capital = [&](extract::StrRef name) {
        return php_folded(facts.str(name)) != facts.str(name);
    };
    if (c_family(facts.language)) {
        return true; // CppNames: macros, parameters, what a `using` shows
    }
    if (facts.language == "rust" && any_def([&](std::uint32_t d) { // FileRecord::rust_moved
            return defs.parent[d] == extract::kNone &&
                   (defs.modifiers[d] & extract::modifier::relocated) != 0;
        })) {
        return true;
    }
    if (facts.language == "php" && any_def([&](std::uint32_t d) { // FileRecord::folded
            return defs.kind[d] == extract::DefKind::function &&
                   (capital(defs.name[d]) || capital(defs.qualified_name[d]));
        })) {
        return true;
    }
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        if (!project_namespace(facts, i).empty()) {
            return true;
        }
    }
    // A class that its path does not name (FileRecord::file_class).
    return std::ranges::any_of(facts.namespace_aliases->target,
                               [](extract::StrRef target) { return target.length == 0; });
}

std::uint32_t package_key(std::string_view package) {
    if (package.empty()) {
        return 0;
    }
    const auto key = static_cast<std::uint32_t>(core::hash64(package));
    return key == 0 ? 1 : key;
}

std::shared_ptr<const FactsSource> in_memory(std::shared_ptr<const extract::FileFacts> facts) {
    if (facts == nullptr) {
        throw core::InvariantError("resolve::in_memory", "no facts",
                                   "pass the extracted facts of the file");
    }
    return std::make_shared<const InMemory>(std::move(facts));
}

} // namespace ulsp::analysis::resolve
