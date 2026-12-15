// Package shop holds every everyday form of a Go declaration.
package shop

import (
	"context"
	"fmt"
	str "strings"
	. "math"
	_ "embed"

	"example.com/shop/store"
)

const Limit = 8

const (
	Small = iota
	Large
	hidden = "x"
)

var Default = New("default")

var (
	count   int
	Verbose bool
)

type ID int64

type Alias = store.Record

type (
	Point struct {
		X, Y float64
	}
	Namer interface {
		Name() string
	}
)

// Shape is anything with an area.
type Shape interface {
	Namer
	Area() float64
	Scale(factor float64) Shape
}

type Number interface {
	~int | ~float64
}

// Shop embeds a store and a mutex-free counter.
type Shop struct {
	store.Base
	*Point
	Name  string `json:"name"`
	items map[ID]Shape
	hook  func(ctx context.Context) error
}

type Stack[T any] struct {
	items []T
}

func New(name string) *Shop {
	return &Shop{Name: str.TrimSpace(name), items: map[ID]Shape{}}
}

func (s *Shop) Add(id ID, shape Shape) {
	s.items[id] = shape
	count++
}

func (s Shop) Total() (total float64) {
	add := func(v float64) { total += v }
	for _, item := range s.items {
		add(Abs(item.Area()))
	}
	return total
}

func (Shop) String() string { return fmt.Sprintf("shop") }

func (s *Stack[T]) Push(item T) {
	s.items = append(s.items, item)
}

func Map[T, U any](in []T, f func(T) U) []U {
	out := make([]U, 0, len(in))
	for _, v := range in {
		out = append(out, f(v))
	}
	return out
}

func Sum[N Number](values ...N) (sum N) {
	for _, v := range values {
		sum += v
	}
	return
}

func (s *Shop) Run(ctx context.Context) error {
	defer fmt.Println("done")
	go s.hook(ctx)
	switch shape := s.items[0].(type) {
	case *Point:
		_ = shape.X
	case nil:
		return fmt.Errorf("no shape")
	}
	p := Point{X: 1, Y: 2}
	stack := Stack[Point]{}
	stack.Push(p)
	return store.Save(ctx, Alias{})
}

func init() {
	Verbose = hidden != ""
}
