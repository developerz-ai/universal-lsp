package geo

type Circle struct {
	R float64
}

func (c *Circle) Area() float64 {
	return c.R * c.scale()
}

func (c *Circle) scale() float64 {
	return 1
}

func NewCircle(r float64) *Circle {
	return &Circle{R: r}
}
