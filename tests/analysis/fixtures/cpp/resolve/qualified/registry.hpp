namespace app::plugin {
struct Plugin {
    int id = 0;
};

struct Location {
    const Plugin* plugin = nullptr;
};
} // namespace app::plugin

namespace app::parse {
struct Served {
    const plugin::Plugin* plugin = nullptr;
};
} // namespace app::parse
