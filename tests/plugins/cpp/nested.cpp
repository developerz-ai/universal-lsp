namespace app::cache::disk {
int size();
} // namespace app::cache::disk

namespace app {
inline namespace v1 {
int version();
} // namespace v1
} // namespace app

int total() {
    return app::cache::disk::size() + app::v1::version();
}
