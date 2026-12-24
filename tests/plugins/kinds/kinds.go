// What each construct of Go is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
package shop

const Limit = 8 // defs: constant Limit

const (
	Open   Status = iota // defs: constant Open
	Closed               // defs: constant Closed
)

var count int // defs: variable count

type Status int // defs: type Status

type Alias = Status // defs: type Alias

type Handler func(id int) error // defs: type Handler

type Shape interface { // defs: interface Shape
	Area() float64 // defs: method Shape.Area
}

type Circle struct { // defs: struct Circle
	Radius float64 // defs: field Circle.Radius
	origin struct {  // defs: field Circle.origin
		x int // defs: field Circle.origin.x
	}
}

type Stack[T any] struct { // defs: struct Stack
	items []T // defs: field Stack.items
}

type (
	Pair struct{ a, b int } // defs: struct Pair | field Pair.a | field Pair.b
	Walker interface{}      // defs: interface Walker
)

func (c *Circle) Area() float64 { return c.Radius } // defs: method Circle.Area

func (s *Stack[T]) Push(item T) { s.items = append(s.items, item) } // defs: method Stack.Push

func NewCircle(r float64) *Circle { // defs: function NewCircle
	type local struct{ r float64 } // defs: struct NewCircle.local | field NewCircle.local.r
	const step = 1
	l := local{r: r}
	return &Circle{Radius: l.r + step}
}
