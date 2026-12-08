#include "store.hpp"

#include <cstdlib>
#include <string>

namespace app {

class Store : public Base {
public:
    virtual int size() const;
    static Store open(const std::string& path);

private:
    int count_ = 0;
};

int Store::size() const {
    return count_;
}

Store Store::open(const std::string& path) {
    const char* dir = std::getenv("STORE_DIR");
    return Store{};
}

} // namespace app

TEST(StoreTest, OpensEmpty) {
    auto s = app::Store::open("x");
    EXPECT_EQ(s.size(), 0);
}
