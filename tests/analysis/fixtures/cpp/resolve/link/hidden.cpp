// A private net::Box with its own f: invisible outside this file.
namespace net {
namespace {
struct Box {
    int f() { return 1; }
};
} // namespace
} // namespace net

// A second `detail`: `detail::helper` in use.cpp must be found by its
// qualified name, not by the namespace being unique.
namespace detail {
int other();
} // namespace detail
