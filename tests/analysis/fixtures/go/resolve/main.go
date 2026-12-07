package main

import (
	"fmt"

	"example.com/shapes/geo"
)

func main() {
	c := geo.NewCircle(1)
	fmt.Println(geo.Double(c))
}
