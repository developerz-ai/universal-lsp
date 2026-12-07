package com.example.users;

import java.util.List;
import org.springframework.web.bind.annotation.GetMapping;

@Entity
@Table(name = "users")
class User {
    private long id;
}

@RestController
@RequestMapping(path = "/users")
public class UserController {
    private final String region = System.getenv("AWS_REGION");

    @GetMapping("/{id}")
    public User show(long id) {
        return find(id);
    }

    private User find(long id) {
        return new User();
    }

    @Test
    void showsAUser() {
        show(1);
    }

    @ParameterizedTest
    void showsMany(long id) {}
}
