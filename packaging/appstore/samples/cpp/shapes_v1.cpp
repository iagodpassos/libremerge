// Shapes: areas, bounding boxes and a scene to draw them in.
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace geometry {

struct Point {
    double x = 0;
    double y = 0;
};

struct Box {
    Point min;
    Point max;
};

class Shape {
public:
    virtual ~Shape() = default;
    virtual double area() const = 0;
    virtual Box bounds() const = 0;
    virtual std::string name() const = 0;
};

class Circle : public Shape {
public:
    Circle(Point center, double radius) : m_center(center), m_radius(radius) {}
    double area() const override { return 3.14159 * m_radius * m_radius; }
    Box bounds() const override
    {
        return { { m_center.x - m_radius, m_center.y - m_radius },
                 { m_center.x + m_radius, m_center.y + m_radius } };
    }
    std::string name() const override { return "circle"; }

private:
    Point m_center;
    double m_radius;
};

class Scene {
public:
    void add(std::unique_ptr<Shape> shape) { m_shapes.push_back(std::move(shape)); }
    double totalArea() const
    {
        double total = 0;
        for (const auto &shape : m_shapes)
            total += shape->area();
        return total;
    }

private:
    std::vector<std::unique_ptr<Shape>> m_shapes;
};

} // namespace geometry
