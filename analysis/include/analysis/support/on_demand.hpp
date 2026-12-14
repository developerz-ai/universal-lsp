// A T that most of its owners leave empty.
#ifndef ULSP_ANALYSIS_SUPPORT_ON_DEMAND_HPP
#define ULSP_ANALYSIS_SUPPORT_ON_DEMAND_HPP

#include <memory>
#include <utility>

namespace ulsp::analysis {

/// One pointer until `edit()` allocates the T; before that it reads as `T{}`.
/// For the facts one language has, in a struct every file keeps. Copies deep.
template <class T>
class OnDemand {
public:
    OnDemand() = default;
    ~OnDemand() = default;

    OnDemand(const OnDemand& other)
        : value_(other.value_ ? std::make_unique<T>(*other.value_) : nullptr) {}

    OnDemand(OnDemand&&) noexcept = default;

    OnDemand& operator=(const OnDemand& other) {
        auto copy = other;
        value_ = std::move(copy.value_);
        return *this;
    }

    OnDemand& operator=(OnDemand&&) noexcept = default;

    const T& operator*() const {
        static const T none{};
        return value_ ? *value_ : none;
    }

    const T* operator->() const { return &**this; }

    T& edit() {
        if (!value_) {
            value_ = std::make_unique<T>();
        }
        return *value_;
    }

    bool allocated() const noexcept { return value_ != nullptr; }

private:
    std::unique_ptr<T> value_;
};

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_SUPPORT_ON_DEMAND_HPP
