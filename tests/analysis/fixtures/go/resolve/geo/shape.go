package geo

// Shape is what Total adds up.
type Shape interface {
	Area() float64
	Name() string
}

var (
	zero  Shape
	names = label{"circle"}
)

const (
	small = iota
	large
)

type label struct{ text string }

// Circle has no Name: the assertion names nothing.
var _ interface{ Area() float64 } = &Circle{}

func Title(s Shape) string {
	return s.Name()
}
