namespace net::a {
int ping();
} // namespace net::a

namespace net::b {
int ping();
} // namespace net::b

namespace alpha {
int pong();
} // namespace alpha

namespace beta {
int pong();
} // namespace beta

namespace outer::alpha {
int pong();
} // namespace outer::alpha

namespace gamma {
int tick();
} // namespace gamma
