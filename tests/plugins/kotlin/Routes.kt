package shop.web

import io.ktor.server.application.Application
import io.ktor.server.routing.*
import org.springframework.web.bind.annotation.GetMapping

class UserRepo {
    fun find(id: Long): User = User(id)
}

data class User(val id: Long)

@RestController
@RequestMapping("/users")
class UserController(private val repo: UserRepo) {
    @GetMapping("/{id}")
    fun show(id: Long): User {
        val fresh = UserRepo()
        fresh.find(id)
        return repo.find(id)
    }

    fun audit(user: User) {
        var count = 0
        count = count + 1
        show(user.id)
    }
}

fun Application.module() {
    routing {
        get("/health") { call.respond("ok") }
        route("/api") {
            post("/users") { call.respond(UserController(UserRepo()).show(1)) }
        }
    }
}
