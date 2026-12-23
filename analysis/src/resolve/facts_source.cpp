#include "analysis/resolve/facts_source.hpp"

#include "engine/core/error.hpp"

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
    std::vector<std::uint32_t> bases;
    for (std::uint32_t k = 0; k < r.size(); ++k) {
        if (r.context[k] == extract::RefContext::inherit) {
            bases.push_back(k);
        }
    }
    keep_rows(r.context, bases);
    keep_rows(r.name, bases);
    keep_rows(r.range, bases);
    keep_rows(r.enclosing, bases);
    keep_rows(r.receiver, bases);
    keep_rows(r.receiver_is_path, bases);
    keep_rows(r.receiver_type, bases);
    keep_rows(r.receiver_via, bases);
    keep_rows(r.guarded, bases);
    keep_rows(r.mixin, bases);
    // Their rows index the references just dropped.
    r.keyword_labels = {};
    r.keyword_calls = {};
    if (f.cpp.allocated()) {
        auto& cpp = f.cpp.edit();
        cpp.argument_call = {};
        cpp.argument_type = {};
        cpp.arity.call = {};
        cpp.arity.passed = {};
        cpp.given = {};
    }
    f.defs.doc = {}; // text to show, no part of any lookup (shifted_facts.cpp)
    f.literals = {};
    f.code_spans = {};
}

std::shared_ptr<const FactsSource> in_memory(std::shared_ptr<const extract::FileFacts> facts) {
    if (facts == nullptr) {
        throw core::InvariantError("resolve::in_memory", "no facts",
                                   "pass the extracted facts of the file");
    }
    return std::make_shared<const InMemory>(std::move(facts));
}

} // namespace ulsp::analysis::resolve
