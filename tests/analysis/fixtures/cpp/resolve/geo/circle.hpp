#include "shape.hpp"

namespace geo {
class Circle : public Shape {
public:
    double area() const override;

    double scale() const { return 1; }
};
} // namespace geo
