package geo

import "testing"

func TestNewCircle(t *testing.T) {
	c := NewCircle(1)
	_ = Double(c)
}
