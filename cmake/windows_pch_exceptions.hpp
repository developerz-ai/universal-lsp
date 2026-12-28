// Read by every file compiled with a precompiled header, after it, on Windows only
// (cmake/BuildSpeed.cmake); the header holds it too.
//
// A `throw` there names the exception's copy constructor in a table, and clang remembers which
// it is only of a throw it reads as text: of one that comes out of a precompiled header it
// writes 0. std::exception_ptr then copies the exception's bytes, and what it owns is freed
// twice (scripts/pch-exceptions.test.ts, which says when clang is fixed and this can go). So
// each type a header throws is thrown here once more, as text and never run. No include guard,
// for that reason. Nothing is left out unseen: each Windows build, the published one too, ends by
// looking for a table without its constructor (scripts/lib/windows-throws.ts).
#include <any>
#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <future>
#include <ios>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <typeinfo>
#include <variant>

#define ULSP_THROWN(type) static_assert(sizeof([](const type& thrown) { throw thrown; }) != 0)

// Every `_THROW` of a header of Microsoft's STL.
ULSP_THROWN(std::bad_any_cast);
ULSP_THROWN(std::bad_array_new_length);
ULSP_THROWN(std::bad_cast);
ULSP_THROWN(std::bad_optional_access);
ULSP_THROWN(std::bad_variant_access);
ULSP_THROWN(std::bad_weak_ptr);
ULSP_THROWN(std::chrono::ambiguous_local_time);
ULSP_THROWN(std::chrono::nonexistent_local_time);
ULSP_THROWN(std::filesystem::filesystem_error);
ULSP_THROWN(std::format_error);
ULSP_THROWN(std::future_error);
ULSP_THROWN(std::invalid_argument);
ULSP_THROWN(std::ios_base::failure);
ULSP_THROWN(std::length_error);
ULSP_THROWN(std::out_of_range);
ULSP_THROWN(std::overflow_error);
ULSP_THROWN(std::range_error);
ULSP_THROWN(std::system_error);

// And of ours, for the targets whose precompiled header holds them.
#if __has_include(<engine/cache/byte_codec.hpp>)
#include <engine/cache/byte_codec.hpp>
#include <engine/core/error.hpp>
ULSP_THROWN(ulsp::cache::CacheRejected);
ULSP_THROWN(ulsp::core::Cancelled);
ULSP_THROWN(ulsp::core::Error); // Result::value()
ULSP_THROWN(ulsp::core::InvariantError);
#if __has_include(<graph-lite.hpp>)
#include <graph-lite.hpp>
ULSP_THROWN(graph_lite::Error);
#endif
#endif

#undef ULSP_THROWN
