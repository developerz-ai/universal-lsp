namespace net {
struct Base {
    int f() { return 0; }
};

struct Box : Base {};
} // namespace net

namespace client {
inline void notify() {}
} // namespace client

struct Wire {
    struct Client {
        void (*notify)();
    } client;
};

namespace detail {
static int helper() {
    return 1;
}
} // namespace detail
