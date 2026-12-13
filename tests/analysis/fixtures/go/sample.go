package shapes

import (
	"fmt"
	str "strings"
)

const Pi = 3.14

var registry = map[string]Shape{}

// Shape has an area.
type Shape interface {
	Area() float64
}

// Circle is round.
type Circle struct {
	Radius float64
}

// Area of the circle.
func (c *Circle) Area() float64 {
	return Pi * c.Radius * c.Radius
}

func describe(s Shape) string {
	name := str.ToUpper("circle")
	return fmt.Sprintf("%s %f", name, s.Area())
}

func TestDescribe(t *testing.T) {
	registry["c"] = &Circle{Radius: 1}
	describe(registry["c"])
}

var (
	first  = describe(nil)
	second string
)

const (
	low = iota
	high
)

var _ Shape = (*Circle)(nil)
