package server

import (
	"net/http"
	"os"

	"github.com/gin-gonic/gin"
)

const DefaultPort = "8080"

type User struct {
	ID   int
	Name string
}

func (User) TableName() string {
	return "users"
}

func port() string {
	if p := os.Getenv("PORT"); p != "" {
		return p
	}
	return DefaultPort
}

func showUser(c *gin.Context) {}

func Routes() *gin.Engine {
	r := gin.Default()
	r.GET("/users/:id", showUser)
	http.HandleFunc("GET /health", nil)
	cache := map[string]string{}
	_ = cache["/not-a-route"]
	return r
}

func TestPort(t *testing.T) {
	_ = port()
}
