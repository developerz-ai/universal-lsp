namespace lib::internal {
struct Store {
    int size = 0;
};

struct PropertyStore {
    int count = 0;
};
} // namespace lib::internal

struct graph_handle {
    lib::internal::Store store;
    const lib::internal::PropertyStore* properties = nullptr;
};
