namespace graph_lite {
namespace internal {
class Store {
public:
    int size() const { return 0; }
};
} // namespace internal
} // namespace graph_lite

namespace app {
class Store {
public:
    int size() const { return 1; }
};
} // namespace app
