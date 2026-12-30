#include "analysis/types/passed.hpp"

#include <cstddef>

namespace ulsp::analysis::types {

void PassedArguments::given(std::uint32_t result, const Arguments* arguments) {
    if (!kept_) {
        return;
    }
    constexpr std::size_t kMostCalls = 64; // of one term, whether or not they pass the same
    auto& calls = by_result_[result];
    calls.told = calls.told && arguments != nullptr && calls.all.size() < kMostCalls;
    if (calls.told) {
        calls.all.push_back(*arguments);
    } else {
        calls.all.clear();
    }
}

void PassedArguments::gives(std::uint32_t result, std::uint32_t call) {
    if (kept_) {
        const auto at = by_call_.find(call);
        made_.insert_or_assign(call, result);
        given(result, at == by_call_.end() ? nullptr : &at->second);
    }
}

void PassedArguments::also(std::uint32_t result, std::uint32_t of) {
    const auto at = result == of ? by_result_.end() : by_result_.find(of);
    if (at == by_result_.end()) {
        return;
    }
    const auto from = at->second; // a copy: what is given next may move it
    if (!from.told) {
        given(result, nullptr);
    }
    for (const auto& arguments : from.all) {
        given(result, &arguments);
    }
}

const PassedArguments::Arguments* PassedArguments::passed_for(std::uint32_t result,
                                                              std::uint32_t call) const {
    const auto made = made_.find(call);
    const auto at = by_call_.find(call);
    return made != made_.end() && made->second == result && at != by_call_.end() ? &at->second
                                                                                 : nullptr;
}

const std::vector<PassedArguments::Arguments>& PassedArguments::of(std::uint32_t result) const {
    static const std::vector<Arguments> none;
    const auto at = by_result_.find(result);
    return at == by_result_.end() ? none : at->second.all;
}

} // namespace ulsp::analysis::types
