// The platform-free half of the transport seam (socket.hpp). The platform
// halves: socket_posix.cpp, socket_win.cpp.
#include "daemon/socket.hpp"

#include <array>
#include <cstdint>
#include <utility>

namespace ulsp::daemon {

OwnedHandle::OwnedHandle(OwnedHandle&& other) noexcept : handle_(other.release()) {}

OwnedHandle& OwnedHandle::operator=(OwnedHandle&& other) noexcept {
    OwnedHandle taken(std::move(other));
    std::swap(handle_, taken.handle_); // `taken` closes what this held
    return *this;
}

NativeHandle OwnedHandle::release() noexcept {
    return std::exchange(handle_, no_handle);
}

std::string pipe_name(const std::filesystem::path& path, std::string_view user) {
    // FNV-1a, 64 bits: stable across builds and versions, unlike std::hash —
    // a shim must find the daemon of another version to hand it off.
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    const auto mix = [&hash](std::string_view bytes) {
        for (const char c : bytes) {
            hash ^= static_cast<unsigned char>(c);
            hash *= 0x100000001b3ULL;
        }
    };
    mix(user);
    mix(std::string_view("\n", 1));
    mix(path.lexically_normal().generic_string());
    constexpr std::array<char, 16> hex = {'0', '1', '2', '3', '4', '5', '6', '7',
                                          '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    std::string name = "ulsp-";
    for (int shift = 60; shift >= 0; shift -= 4) {
        name += hex[static_cast<std::size_t>((hash >> shift) & 0xFU)];
    }
    return name;
}

} // namespace ulsp::daemon
