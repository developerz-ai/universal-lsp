#include "shape.hpp"

#include <vector>

namespace geo {

class Shape {
public:
    virtual double area() const = 0;
};

class Circle : public Shape {
public:
    explicit Circle(double r) : r_(r) {}

    double area() const override { return 3.14 * r_ * r_; }

private:
    double r_;
};

static double total(const std::vector<Shape*>& shapes) {
    double sum = 0;
    for (auto* s : shapes) {
        sum += s->area();
    }
    return sum;
}

} // namespace geo

double geo_helper() {
    auto* c = new geo::Circle(2.0);
    return c->area();
}

TEST(Geo, Area) {
    geo_helper();
}
