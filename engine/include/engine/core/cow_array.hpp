// A copy-on-write segmented array: the storage of published read models.
// Copying one is O(size / 4096) pointer copies — the copy shares every
// segment — and a write clones only the segment it lands in. That is what
// lets a commit publish a new snapshot without rebuilding the old one: the
// next version shares everything the change did not touch.
//
// The protocol: the committer copies the PUBLISHED (const, never written
// again) version, writes the copy, and publishes the copy as const. A copy
// writes in place only segments it allocated itself, so a published array is
// never written — readers on other threads need no lock and no
// reference-count tricks. A segment may also alias memory owned elsewhere (a
// mapped cache section, kept alive by `keep`): reading is zero-copy, writing
// clones it.
#ifndef ULSP_ENGINE_CORE_COW_ARRAY_HPP
#define ULSP_ENGINE_CORE_COW_ARRAY_HPP

#include "engine/core/error.hpp"
#include "engine/core/packed_scalar_column.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ulsp::core {

template <class T, bool packed = false>
class CowArray {
    static_assert(!packed || std::is_enum_v<T> || std::is_unsigned_v<T> ||
                  std::is_same_v<T, float>);

public:
    static constexpr std::size_t segment_bits = 12;
    static constexpr std::size_t segment_size = std::size_t{1} << segment_bits;

    CowArray() = default;
    ~CowArray() = default;

    /// Shares every segment; the copy clones before it writes. Copy only from
    /// an array nobody writes again — a published version, held const.
    CowArray(const CowArray& other) : segments_(other.segments_), size_(other.size_) {
        forget_writes();
    }

    CowArray& operator=(const CowArray& other) {
        if (this != &other) {
            CowArray copy(other);
            *this = std::move(copy);
        }
        return *this;
    }

    CowArray(CowArray&&) noexcept = default;
    CowArray& operator=(CowArray&&) noexcept = default;

    /// Zero-copy over `data` (which `keep` keeps alive and nobody writes):
    /// the segments alias it until a write clones them.
    static CowArray adopt(std::span<const T> data, const std::shared_ptr<const void>& keep)
        requires std::is_trivially_copyable_v<T>
    {
        CowArray out;
        for (std::size_t at = 0; at < data.size(); at += segment_size) {
            const auto n = std::min(segment_size, data.size() - at);
            out.segments_.push_back({std::shared_ptr<const T>(keep, data.data() + at), nullptr,
                                     static_cast<std::uint32_t>(n)});
        }
        out.size_ = data.size();
        return out;
    }

    /// Zero-copy over segments stored apart (a cache's per-segment chunks):
    /// every segment but the last holds exactly `segment_size` elements.
    /// Throws InvariantError otherwise.
    static CowArray adopt_segments(std::span<const std::span<const T>> segments,
                                   const std::shared_ptr<const void>& keep)
        requires std::is_trivially_copyable_v<T>
    {
        CowArray out;
        for (std::size_t i = 0; i < segments.size(); ++i) {
            const auto& s = segments[i];
            const bool last = i + 1 == segments.size();
            if (s.size() > segment_size || (!last && s.size() != segment_size) ||
                (s.empty() && segments.size() > 1)) {
                throw InvariantError("core::CowArray::adopt_segments",
                                     "segment " + std::to_string(i) + " holds " +
                                         std::to_string(s.size()) + " elements",
                                     "store every segment but the last full");
            }
            if (s.empty()) {
                continue;
            }
            out.segments_.push_back({std::shared_ptr<const T>(keep, s.data()), nullptr,
                                     static_cast<std::uint32_t>(s.size())});
            out.size_ += s.size();
        }
        return out;
    }

    static CowArray adopt_packed_segments(std::span<const PackedScalarColumn> segments,
                                          const std::shared_ptr<const void>& keep)
        requires packed
    {
        CowArray out;
        for (std::size_t i = 0; i < segments.size(); ++i) {
            const auto& segment = segments[i];
            if (segment.scalar_bytes() != sizeof(T)) {
                throw InvariantError("core::CowArray::adopt_packed_segments",
                                     "wrong scalar width in segment " + std::to_string(i),
                                     "use the array's element width");
            }
            if (segment.size() > segment_size || segment.size() == 0 ||
                (i + 1 < segments.size() && segment.size() != segment_size)) {
                throw InvariantError("core::CowArray::adopt_packed_segments",
                                     "invalid row count in segment " + std::to_string(i),
                                     "store every segment but the last full");
            }
            out.segments_.push_back({std::shared_ptr<const T>(keep, nullptr), nullptr,
                                     static_cast<std::uint32_t>(segment.size()), segment});
            out.size_ += segment.size();
        }
        return out;
    }

    std::size_t size() const noexcept { return size_; }

    bool empty() const noexcept { return size_ == 0; }

    using Read = std::conditional_t<packed, T, const T&>;

    Read operator[](std::size_t i) const noexcept {
        const auto& segment = segments_[i >> segment_bits];
        const auto local = i & (segment_size - 1);
        if constexpr (packed) {
            if (segment.encoding) {
                return decode(*segment.encoding, local);
            }
        }
        return segment.data.get()[local];
    }

    /// Bounds-checked read: InvariantError past the end.
    Read at(std::size_t i) const {
        check(i, "at");
        return (*this)[i];
    }

    /// A writable reference to element `i`, cloning its segment if shared.
    T& mut(std::size_t i) {
        check(i, "mut");
        return writable(i >> segment_bits)[i & (segment_size - 1)];
    }

    void set(std::size_t i, T value) { mut(i) = std::move(value); }

    void push_back(T value) {
        const auto seg = size_ >> segment_bits;
        if (seg == segments_.size()) {
            auto fresh = std::make_shared<T[]>(segment_size);
            T* mine = fresh.get();
            segments_.push_back({std::shared_ptr<const T>(std::move(fresh), mine), mine, 0});
        }
        T* data = writable(seg);
        data[size_ & (segment_size - 1)] = std::move(value);
        ++segments_[seg].filled;
        ++size_;
    }

    /// Grows to `n` elements, appending copies of `value`.
    void resize(std::size_t n, const T& value) {
        if (n < size_) {
            throw InvariantError("core::CowArray::resize",
                                 "shrinking from " + std::to_string(size_) + " to " +
                                     std::to_string(n),
                                 "a CowArray only grows; build a new one to drop elements");
        }
        while (size_ < n) {
            push_back(value);
        }
    }

    /// Calls `fn(std::span<const T>)` for each segment's elements, in order:
    /// how a cache writes the array without flattening it first.
    template <class F>
    void for_each_span(F&& fn) const {
        for (const auto& s : segments_) {
            if constexpr (packed) {
                if (s.encoding) {
                    std::vector<T> values(s.filled);
                    unpack(*s.encoding, values.data());
                    fn(std::span<const T>(values));
                    continue;
                }
            }
            fn(std::span<const T>(s.data.get(), s.filled));
        }
    }

    /// The previously mapped encoding is passed through unchanged when a
    /// checkpoint writes this version of the array again.
    template <class F>
    void for_each_segment(F&& fn) const
        requires packed
    {
        for (const auto& s : segments_) {
            if (s.encoding) {
                fn(std::span<const T>{}, s.encoding->bytes());
            } else {
                fn(std::span<const T>(s.data.get(), s.filled), std::string_view{});
            }
        }
    }

    std::vector<T> to_vector() const {
        std::vector<T> out;
        out.reserve(size_);
        for_each_span([&](std::span<const T> s) { out.insert(out.end(), s.begin(), s.end()); });
        return out;
    }

private:
    struct NoEncoding {};

    struct Segment {
        std::shared_ptr<const T> data;
        /// Non-null while this array alone may write the segment in place.
        T* mine = nullptr;
        /// Elements written (a clone copies these, not the capacity).
        std::uint32_t filled = 0;
#if defined(_MSC_VER)
        [[msvc::no_unique_address]]
#else
        [[no_unique_address]]
#endif
        std::conditional_t<packed, std::optional<PackedScalarColumn>, NoEncoding> encoding{};
    };

    static T decode(const PackedScalarColumn& column, std::size_t i) noexcept
        requires packed
    {
        const auto bits = column[i];
        if constexpr (std::is_same_v<T, float>) {
            return std::bit_cast<float>(static_cast<std::uint32_t>(bits));
        }
        return static_cast<T>(bits);
    }

    static void unpack(const PackedScalarColumn& column, T* values)
        requires packed
    {
        column.copy_to(std::as_writable_bytes(std::span(values, column.size())));
    }

    void forget_writes() noexcept {
        for (auto& s : segments_) {
            s.mine = nullptr;
        }
    }

    void check(std::size_t i, const char* op) const {
        if (i >= size_) {
            throw InvariantError(std::string("core::CowArray::") + op,
                                 "index " + std::to_string(i) + " of " + std::to_string(size_),
                                 "index below size()");
        }
    }

    /// The segment's data, cloned first unless this array may write it in place.
    T* writable(std::size_t seg) {
        auto& s = segments_[seg];
        if (s.mine == nullptr) {
            auto fresh = std::make_shared<T[]>(segment_size);
            if constexpr (packed) {
                if (s.encoding) {
                    unpack(*s.encoding, fresh.get());
                    s.encoding.reset();
                } else {
                    std::copy_n(s.data.get(), s.filled, fresh.get());
                }
            } else {
                std::copy_n(s.data.get(), s.filled, fresh.get());
            }
            s.mine = fresh.get();
            s.data = std::shared_ptr<const T>(std::move(fresh), s.mine);
        }
        return s.mine;
    }

    std::vector<Segment> segments_;
    std::size_t size_ = 0;
};

template <class T>
using PackedCowArray = CowArray<T, true>;

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_COW_ARRAY_HPP
