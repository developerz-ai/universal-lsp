// Forms the reviewers found missing or wrong, one test per framework form:
// each says what the framework itself registers.
#include "routes_served.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::analysis::test::served;

TEST(RouteMore, AspNetRouteAloneOnAnActionTakesEveryMethod) {
    EXPECT_EQ(
        served({{"C.cs", "[Route(\"api\")]\npublic class HealthController {\n"
                         "  [Route(\"health\")] public void Check() {}\n"
                         "  [Route(\"/root\")] public void Root() {}\n"
                         "  [HttpGet] [Route(\"both\")] public void Both() {}\n"
                         "  [Route(\"one\"), HttpPost] public void One() {}\n"
                         "  [Route(\"logs\")] public void Logs() { Log(\"[HttpGet]\"); }\n}\n"}}),
        "ANY /api/health -> C.cs:HealthController.Check\n"
        "ANY /api/logs -> C.cs:HealthController.Logs\n"
        "ANY /root -> C.cs:HealthController.Root\n"
        "GET /api/both -> C.cs:HealthController.Both\n"
        "POST /api/one -> C.cs:HealthController.One\n");
}

TEST(RouteMore, AspNetControllerTokenInAnActionsTemplate) {
    EXPECT_EQ(served({{"C.cs", "public class ItemsController {\n"
                               "  [HttpGet(\"[controller]/items\")] public void List() {}\n}\n"}}),
              "GET /Items/items -> C.cs:ItemsController.List\n");
}

TEST(RouteMore, AspNetGroupBoundToAChainOfGroups) {
    EXPECT_EQ(served({{"Program.cs", "static class Program {\n  static void Show() {}\n"
                                     "  static void Main() {\n"
                                     "    var g = app.MapGroup(\"/api\").MapGroup(\"/v1\");\n"
                                     "    g.MapGet(\"/x\", Show);\n"
                                     "    var t = app.MapGroup(\"/t\").WithTags(\"t\");\n"
                                     "    t.MapGet(\"/y\", Show);\n  }\n}\n"}}),
              "GET /api/v1/x -> Program.cs:Program.Show\n"
              "GET /t/y -> Program.cs:Program.Show\n");
}

TEST(RouteMore, PhoenixPlugsServeTheirRoutes) {
    EXPECT_EQ(served({{"lib/web/router.ex", "defmodule Web.Router do\n  scope \"/\", Web do\n"
                                            "    get \"/health\", HealthPlug, []\n"
                                            "    get \"/ping\", PingPlug\n  end\nend\n"}}),
              "GET /health\nGET /ping\n");
}

TEST(RouteMore, DjangoAppendedPatterns) {
    EXPECT_EQ(served({{"shop/urls.py", "from . import views\nurlpatterns = []\n"
                                       "urlpatterns.append(path('users/', views.show))\n"
                                       "urlpatterns.extend([path('a/', views.show)])\n"},
                      {"shop/views.py", "def show(request):\n    pass\n"}}),
              "ANY /a/ -> shop/views.py:show\nANY /users/ -> shop/views.py:show\n");
}

TEST(RouteMore, ActixRouteAttributeNamesItsMethods) {
    EXPECT_EQ(served({{"src/main.rs", "#[route(\"/x\", method = \"GET\", method = \"HEAD\")]\n"
                                      "async fn show() {}\n"
                                      "#[route(\"/y\", method /* a */ = /* b */ \"POST\")]\n"
                                      "async fn make() {}\n"}}),
              "GET|HEAD /x -> src/main.rs:show\nPOST /y -> src/main.rs:make\n");
}

// `api` is what an HTTP client is called as often as a router (`const api =
// axios.create()`): a parameter of that name is no router until the file says
// so, by making one. Fewer routes, never a client's call taken for one.
TEST(RouteMore, AParameterNamedApiIsNoRouterByItsName) {
    for (const std::string file : {"a.js", "a.ts", "a.tsx"}) {
        EXPECT_EQ(served({{file, "function list() {}\n"
                                 "function register(api) { api.get('/users', list); }\n"
                                 "function made() {\n  const api = express.Router();\n"
                                 "  api.get('/made', list);\n}\n"}}),
                  "GET /made -> " + file + ":list\n")
            << file;
    }
}

} // namespace
