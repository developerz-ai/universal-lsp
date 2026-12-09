#include "analysis/resolve/facts_source.hpp"

#include "engine/core/error.hpp"

#include <utility>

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

} // namespace

std::shared_ptr<const FactsSource> in_memory(std::shared_ptr<const extract::FileFacts> facts) {
    if (facts == nullptr) {
        throw core::InvariantError("resolve::in_memory", "no facts",
                                   "pass the extracted facts of the file");
    }
    return std::make_shared<const InMemory>(std::move(facts));
}

} // namespace ulsp::analysis::resolve
