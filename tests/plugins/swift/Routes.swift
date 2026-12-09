import Vapor
import Testing

final class UserRepo {
    func find(_ id: Int) -> User {
        return User(id: id)
    }
}

struct User {
    let id: Int
}

final class UserController {
    private let repo: UserRepo

    init(repo: UserRepo) {
        self.repo = repo
    }

    func show(_ id: Int) -> User {
        let fresh = UserRepo()
        _ = fresh.find(id)
        return repo.find(id)
    }

    func audit(_ user: User) {
        var count = 0
        count = count + 1
        _ = show(user.id)
    }
}

func routes(_ app: Application) throws {
    let users = UserController(repo: UserRepo())
    app.get("health") { req in "ok" }
    app.get("status", use: healthHandler)
    app.post("users", ":id") { req in users.show(1).id }
    app.get("users", ":id", use: healthHandler)
}

@Test func showsAUser() {
    let controller = UserController(repo: UserRepo())
    #expect(controller.show(1).id == 1)
}
