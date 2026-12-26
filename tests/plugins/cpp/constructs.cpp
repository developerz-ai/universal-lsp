// Everyday C++: every form a definition, an include or a use takes.
#include "shop/store.hpp"

#include <memory>
#include <string>
#include <vector>

#define SHOP_LIMIT 8

namespace shop {

using Id = unsigned long;
typedef std::vector<Id> Ids;
using std::string;
using namespace std::literals;

inline constexpr int kLimit = SHOP_LIMIT;
extern int counter;

enum class Color : unsigned char { Red, Green };

enum Legacy { kOld, kNew };

template <typename T>
concept HasArea = requires(const T& t) {
    { t.area() } -> std::convertible_to<double>;
};

struct Point {
    double x = 0;
    double y = 0;
    bool operator==(const Point&) const = default;

    Point operator+(const Point& other) const { return {x + other.x, y + other.y}; }
};

class Shape {
public:
    Shape() = default;

    explicit Shape(string name) : name_(std::move(name)) {}

    virtual ~Shape() = default;
    Shape(const Shape&) = delete;

    virtual double area() const = 0;
    virtual void scale(double factor);

    const string& name() const noexcept { return name_; }

    static int count() { return count_; }

    friend bool operator<(const Shape& a, const Shape& b);

    explicit operator bool() const { return !name_.empty(); }

    struct Options {
        bool filled;
    };
    enum class Kind { Plain, Fancy };
    using Ptr = std::unique_ptr<Shape>;

protected:
    string name_;

private:
    static int count_;
    mutable double cache_ = 0;
};

class Square final : public Shape, private Point {
public:
    using Shape::Shape;

    Square(double side) : Shape("square"), side_(side) {}

    double area() const override { return side_ * side_; }

    void scale(double factor) override;

private:
    double side_;
};

template <typename T, std::size_t N = 4>
class Stack {
public:
    void push(T item) { items_.push_back(std::move(item)); }

    template <typename U>
    U convert() const;
    T pop();

private:
    std::vector<T> items_;
};

template <typename T, std::size_t N>
T Stack<T, N>::pop() {
    T item = items_.back();
    items_.pop_back();
    return item;
}

template <>
class Stack<bool> {};

template <typename T>
using Pile = Stack<T, 8>;

int Shape::count_ = 0;

void Shape::scale(double) {}

void Square::scale(double factor) {
    side_ *= factor;
}

bool operator<(const Shape& a, const Shape& b) {
    return a.area() < b.area();
}

template <HasArea T>
double total(const std::vector<T>& shapes) {
    auto add = [](double a, double b) { return a + b; };
    double sum = 0;
    for (const auto& shape : shapes) {
        sum = add(sum, shape.area());
    }
    return sum;
}

namespace detail {
inline namespace v1 {
int helper(int value) {
    return value + kLimit;
}
} // namespace v1
} // namespace detail

namespace {
int hidden() {
    return detail::helper(1);
}
} // namespace

namespace fs = store::files;

auto make(double side) -> Shape::Ptr {
    auto square = std::make_unique<Square>(side);
    if (auto opened = store::open("x"); opened && *square) {
        counter += hidden();
    }
    Stack<Point> points;
    points.push(Point{1, 2} + Point{});
    return square;
}

} // namespace shop

extern "C" int shop_main(int argc, char** argv) {
    return static_cast<int>(shop::make(argc)->area());
}

// A class with a variable behind its body keeps its name, and its members theirs.
class Meter {
public:
    int read() const;

    enum Level { low, high } level = low;

private:
    int unit_ = 0;
} main_meter, *spare_meter;

int Meter::read() const {
    return level == high ? unit_ : main_meter.read();
}

#ifdef HOOKS
Meter* (*copy_meter)(Meter* from);
API Meter* (*spare_of)(Meter* from)ATTR;

int product(int a, int (*b)(int), int c) {
    a* (*b)(c);
    return a;
}
#endif
