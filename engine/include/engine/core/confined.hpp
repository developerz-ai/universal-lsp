// A value that only work on its strand can reach. What one thread at a time changes, in
// the background, is easily read from another by oversight: the read compiles, and is
// right in every run that does not meet the change. Here it does not compile: the value
// is handed to the work posted, and to nobody else.
//
// Give out copies, or a shared_ptr to what never changes: a pointer, a span or an
// iterator into the value leaves the strand with its reader.
#ifndef ULSP_ENGINE_CORE_CONFINED_HPP
#define ULSP_ENGINE_CORE_CONFINED_HPP

#include "engine/core/strand.hpp"

#include <exception>
#include <future>
#include <type_traits>
#include <utility>

namespace ulsp::core {

template <class T>
class Confined {
public:
    Confined(BackgroundPool& pool, T value) : value_(std::move(value)), strand_(pool) {}

    /// Runs `fn(value)` after all that was posted before it, and returns at once.
    /// `fn` must not throw (Strand).
    template <class F>
    void post(F&& fn) {
        strand_.post([this, fn = std::forward<F>(fn)]() mutable { fn(value_); });
    }

    /// The same, and waits for it: what it returns, or what it throws. Not from work
    /// posted here, which would wait for itself.
    template <class F>
    std::invoke_result_t<F&, T&> run(F&& fn) {
        using Result = std::invoke_result_t<F&, T&>;
        static_assert(!std::is_reference_v<Result> && !std::is_pointer_v<Result>,
                      "return a copy: a reference to the value is read off its strand");
        std::promise<Result> promise;
        auto result = promise.get_future();
        strand_.post([this, &fn, promise = std::move(promise)]() mutable {
            try {
                if constexpr (std::is_void_v<Result>) {
                    fn(value_);
                    promise.set_value();
                } else {
                    promise.set_value(fn(value_));
                }
            } catch (...) {
                promise.set_exception(std::current_exception());
            }
        });
        return result.get();
    }

private:
    T value_;
    Strand strand_; // last: drained before the value its work changes dies
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_CONFINED_HPP
