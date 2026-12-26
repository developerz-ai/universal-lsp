// What each construct of C++ is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
// clang-format off
#include <vector>

namespace shop { // defs: module shop

using Id = unsigned long; // defs: type shop::Id
typedef std::vector<Id> Ids; // defs: type shop::Ids
template <typename T>
using Pile = std::vector<T>; // defs: type shop::Pile

template <typename T>
concept HasArea = requires(const T& t) { t.area(); }; // defs: interface shop::HasArea

enum class Color : unsigned char { // defs: enum shop::Color
    Red, // defs: enum_member shop::Color::Red
    Green // defs: enum_member shop::Color::Green
};
enum class Later : int; // defs: enum shop::Later
enum Legacy { kOld }; // defs: enum shop::Legacy | enum_member shop::Legacy::kOld

struct Point { // defs: struct shop::Point
    double norm() const; // defs: method shop::Point::norm
};
union Bits { // defs: struct shop::Bits
    int whole; // defs: field shop::Bits::whole
};
typedef struct Tagged { // defs: struct shop::Tagged
    int port() const { return 0; } // defs: method shop::Tagged::port
} Tagged;

class Shape { // defs: class shop::Shape
public:
    Shape() = default; // defs: method shop::Shape::Shape
    explicit Shape(Id id); // defs: method shop::Shape::Shape
    virtual double area() const = 0; // defs: method shop::Shape::area
    Color color() const { return Color::Red; } // defs: method shop::Shape::color
    static int count(); // defs: method shop::Shape::count
    template <typename T>
    void push(T item); // defs: method shop::Shape::push
    struct Options { // defs: struct shop::Shape::Options
        enum class Kind { Plain }; // defs: enum shop::Shape::Options::Kind | enum_member shop::Shape::Options::Kind::Plain
    };
    // Only made a friend: `shop::swap`, declared elsewhere, and never a `Shape::swap`.
    friend void swap(Shape& a, Shape& b);
    // One with a body is written here and nowhere else, and named by where it is written. To
    // C++ it is `shop`'s, but no lookup finds it by that name either: only a `Shape` argument.
    friend int weight(const Shape&) { return 1; } // defs: function shop::Shape::weight
};

template <typename T>
class Stack { // defs: class shop::Stack
    T pop(); // defs: method shop::Stack::pop
};
template <>
struct Stack<bool> { // defs: struct shop::Stack<bool>
};

int Shape::count() { return 0; } // defs: method shop::Shape::count
double Point::norm() const { return 0; } // defs: method shop::Point::norm

const double PI = 3.14; // defs: constant shop::PI
constexpr const char* NAME = "shop"; // defs: constant shop::NAME
const char* cursor = "a"; // defs: variable shop::cursor
int counter = 0; // defs: variable shop::counter

int total(const std::vector<Id>& ids); // defs: function shop::total
int total(const std::vector<Id>& ids) { // defs: function shop::total
    enum Color c = Color::Red;
    return static_cast<int>(ids.size()) + (c == Color::Red ? 1 : 0);
}

TEST_F(Store, Opens) {} // defs: function shop::Store.Opens

} // namespace shop
