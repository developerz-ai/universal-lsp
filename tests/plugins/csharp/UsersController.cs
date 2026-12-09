using Microsoft.AspNetCore.Mvc;
using static System.Math;
using Json = System.Text.Json.JsonSerializer;

namespace Shop.Web;

public class UserRepo
{
    public User Find(int id) => new User(id);
}

public record User(int Id);

[ApiController]
[Route("api/users")]
public class UsersController : ControllerBase
{
    private readonly UserRepo _repo;

    public UsersController(UserRepo repo)
    {
        _repo = repo;
    }

    [HttpGet("{id}")]
    public User Show(int id)
    {
        var fresh = new UserRepo();
        fresh.Find(id);
        return _repo.Find(id);
    }

    [HttpPost]
    public void Audit(User user)
    {
        int count = 0;
        count = count + 1;
        Show(user.Id);
    }
}

public static class Endpoints
{
    public static void Map(WebApplication app)
    {
        app.MapGet("/health", () => "ok");
        app.MapPost("/users", (UserRepo repo) => repo.Find(1));
        Identity<int>(1);
    }

    static T Identity<T>(T value) => value;
}
