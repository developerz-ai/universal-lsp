// Routes written in the less common of each framework's spellings: a qualified
// annotation, a keyword path, a chain of methods, a handler made by a call.
// Where the source does not name what serves a route, the route stands alone.
#include "routes_served.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

using test::served;

TEST(RouteForms, TwoRoutesOfOneNameKeepTheirOwnEdges) {
    EXPECT_EQ(served({{"a.ts", "function show() {}\napp.get('/x', show);\n"},
                      {"b.ts", "app.get('/x', missing);\n"}}),
              "GET /x @a.ts:2 -> a.ts:show\nGET /x @b.ts:1\n");
    EXPECT_EQ(served({{"a.ts", "app.get('/x', missing);\n"},
                      {"b.ts", "function show() {}\napp.get('/x', show);\n"}}),
              "GET /x @a.ts:1\nGET /x @b.ts:2 -> b.ts:show\n");
}

TEST(RouteForms, AHandlerMadeByACallIsNotTheArgumentOfTheCall) {
    for (const std::string file : {"a.js", "a.ts", "a.tsx"}) {
        EXPECT_EQ(served({{file, "function loadPolicy() {}\n"
                                 "app.get('/x', makeHandler(loadPolicy));\n"}}),
                  "GET /x\n")
            << file;
    }
    EXPECT_EQ(served({{"a.go", "package a\nfunc conf() {}\nfunc list() {}\n"
                               "func add() {\n  r.GET(\"/f\", build(conf))\n"
                               "  mux.Handle(\"/w\", http.HandlerFunc(list))\n}\n"}}),
              "ANY /w -> a.go:list\nGET /f\n");
}

TEST(RouteForms, ARouterIsWhatTheFileMakesOne) {
    for (const std::string file : {"a.js", "a.ts", "a.tsx"}) {
        EXPECT_EQ(served({{file, "function show() {}\n"
                                 "const api = express.Router();\n"
                                 "api.get('/users', show);\n"}}),
                  "GET /users -> " + file + ":show\n")
            << file;
        EXPECT_EQ(served({{file, "function options() {}\napi.get('/client-call', options);\n"}}),
                  "")
            << file;
        EXPECT_EQ(served({{file, "function show() {}\napi.get('/early', show);\n"
                                 "const api = express.Router();\n"
                                 "function other() {\n  api.get('/inner', show);\n}\n"}}),
                  "")
            << file << ": before it is a router, and in another block";
    }
}

TEST(RouteForms, EveryLinkOfAChainOfMethods) {
    EXPECT_EQ(served({{"a.js", "function a() {}\nfunction b() {}\nfunction c() {}\n"
                               "function d() {}\n"
                               "router.route('/i').get(a).post(b).put(c).delete(d);\n"}}),
              "DELETE /i -> a.js:d\nGET /i -> a.js:a\nPOST /i -> a.js:b\nPUT /i -> a.js:c\n");
    EXPECT_EQ(served({{"src/main.rs", "fn g() {}\nfn p() {}\nfn u() {}\nfn d() {}\n"
                                      "fn app() -> Router {\n"
                                      "  Router::new().route(\"/x\", "
                                      "get(g).post(p).put(u).delete(d))\n}\n"}}),
              "DELETE /x -> src/main.rs:d\nGET /x -> src/main.rs:g\n"
              "POST /x -> src/main.rs:p\nPUT /x -> src/main.rs:u\n");
}

TEST(RouteForms, AspNetMapServesEveryMethod) {
    EXPECT_EQ(served({{"P.cs", "static class P {\n  static void H() {}\n  static void Main() {\n"
                               "    app.Map(\"/legacy\", (HttpContext ctx) => "
                               "ctx.Response.WriteAsync(\"ok\"));\n"
                               "    app.Map(\"/h\", H);\n"
                               "    mapper.Map(\"dto\", H);\n  }\n}\n"}}),
              "ANY /h -> P.cs:P.H\nANY /legacy\n");
}

TEST(RouteForms, PhoenixLiveAndForward) {
    EXPECT_EQ(served({{"lib/router.ex", "defmodule MyWeb.Router do\n"
                                        "  scope \"/app\", MyWeb do\n"
                                        "    live \"/dashboard\", DashboardLive, :index\n"
                                        "    forward \"/api\", ApiRouter\n"
                                        "  end\nend\n"}}),
              "ANY /app/api\nGET /app/dashboard\n");
}

TEST(RouteForms, GoHostsAndHandlersOfAnyShape) {
    EXPECT_EQ(served({{"main.go", "package main\nfunc show() {}\n"
                                  "type healthHandler struct{}\n"
                                  "func routes() {\n"
                                  "  mux.HandleFunc(\"GET api.example.com/health\", show)\n"
                                  "  mux.HandleFunc(\"GET /health\", show)\n"
                                  "  mux.HandleFunc(\"shop.example.com/\", show)\n"
                                  "  mux.Handle(\"/ready\", &healthHandler{})\n"
                                  "  http.HandleFunc(\"GET /none\", nil)\n}\n"}}),
              "ANY /ready\n"
              "ANY shop.example.com/ -> main.go:show\n"
              "GET /health -> main.go:show\n"
              "GET api.example.com/health -> main.go:show\n");
}

TEST(RouteForms, JavaQualifiedAnnotationsAndEmptyArguments) {
    EXPECT_EQ(served({{"src/A.java",
                       "class A {\n"
                       "  @org.springframework.web.bind.annotation.GetMapping(\"/x\") X x() {}\n"
                       "  @javax.ws.rs.GET @javax.ws.rs.Path(\"/y\") X y() {}\n"
                       "  @GET() @Path(\"/z\") X z() {}\n}\n"}}),
              "GET /x -> src/A.java:A.x\nGET /y -> src/A.java:A.y\nGET /z -> src/A.java:A.z\n");
    EXPECT_EQ(served({{"src/B.java", "@org.springframework.web.bind.annotation.RequestMapping("
                                     "\"/api\")\nclass B {\n"
                                     "  @PostMapping(\"/p\") X p() {}\n}\n"}}),
              "POST /api/p -> src/B.java:B.p\n");
}

TEST(RouteForms, KtorPathsWithoutASlash) {
    EXPECT_EQ(served({{"App.kt", "fun load() {}\n"
                                 "fun Application.module() {\n  routing {\n"
                                 "    route(\"/api\") {\n"
                                 "      get(\"users\") { load() }\n    }\n  }\n}\n"}}),
              "GET /api/users -> App.kt:load\n");
}

TEST(RouteForms, LaravelViewsRedirectsAndVariables) {
    EXPECT_EQ(served({{"routes/web.php", "<?php\n"
                                         "Route::view('/welcome', 'welcome');\n"
                                         "Route::redirect('/old', '/new');\n"
                                         "Route::get('/x', $handler);\n"
                                         "Route::get('title');\n"}}),
              "ANY /old\nGET /welcome\nGET /x\n");
}

// Known limit, pinned: a query cannot say "unless the file imports another
// Route". Such a file does not run (Symfony's attribute has no static get), so
// no route file holds one; docs/plugins/authoring.md lists it.
TEST(RouteForms, LaravelIsReadWhateverRouteTheFileImports) {
    EXPECT_EQ(served({{"web.php", "<?php\nuse Symfony\\Component\\Routing\\Attribute\\Route;\n"
                                  "class U { public function show() {} }\n"
                                  "Route::get('/u', [U::class, 'show']);\n"}}),
              "GET /u -> web.php:U::show\n");
}

TEST(RouteForms, SymfonyDoubleQuotedArguments) {
    EXPECT_EQ(served({{"C.php", "<?php\n#[Route(path: \"/shop\")]\nclass C {\n"
                                "  #[Route(path: \"/users\", methods: [\"GET\"])]\n"
                                "  public function users() {}\n"
                                "  #[Route(\"/one\", methods: \"POST\")]\n"
                                "  public function one() {}\n}\n"}}),
              "GET /shop/users -> C.php:C::users\nPOST /shop/one -> C.php:C::one\n");
}

TEST(RouteForms, PythonKeywordPathsRawStringsAndMethods) {
    EXPECT_EQ(served({{"api.py", "@router.get(path=\"/items\")\ndef items(): pass\n"
                                 "@app.route(rule='/r')\ndef r(): pass\n"}}),
              "GET /items -> api.py:items\nGET /r -> api.py:r\n");
    EXPECT_EQ(served({{"raw.py", "@app.get(R\"/users\")\ndef users(): pass\n"}}),
              "GET /users -> raw.py:users\n");
    EXPECT_EQ(served({{"route.py", "@app.route(R'/users')\ndef users(): pass\n"}}),
              "GET /users -> route.py:users\n");
    EXPECT_EQ(served({{"late.py", "def load(): pass\n"
                                  "app.add_api_route('/late', load, methods=['GET'])\n"
                                  "app.add_url_rule('/rule', view_func=load)\n"
                                  "app.add_api_route('/both', load, methods=['PUT', 'POST'])\n"}}),
              "GET /late -> late.py:load\nGET /rule -> late.py:load\n"
              "PUT|POST /both -> late.py:load\n");
}

TEST(RouteForms, DjangoListsOnEitherSideOfAPlus) {
    EXPECT_EQ(served({{"shop/urls.py", "def health(request): pass\n"
                                       "def more(request): pass\n"
                                       "urlpatterns = base + [path('health/', health)]\n"
                                       "urlpatterns += extra + [path('more/', more)]\n"}}),
              "ANY /health/ -> shop/urls.py:health\nANY /more/ -> shop/urls.py:more\n");
}

TEST(RouteForms, ActixQualifiedAttributes) {
    EXPECT_EQ(served({{"src/main.rs", "#[actix_web::get(\"/health\")]\nasync fn health() {}\n"}}),
              "GET /health -> src/main.rs:health\n");
}

TEST(RouteForms, ActixAttributesAmongOthers) {
    for (const std::string attribute :
         {"get(\"/health\")", "route(\"/health\", method = \"GET\")"}) {
        std::string between; // what else is said of the handler
        for (int i = 0; i < 7; ++i) {
            between += "#[guard(" + std::to_string(i) + ")]\n";
        }
        for (const std::string& each : {between, std::string(" // open to all\n#[guard(1)]\n")}) {
            EXPECT_EQ(
                served({{"src/main.rs", "#[" + attribute + "]" + each + "async fn health() {}\n"}}),
                "GET /health -> src/main.rs:health\n");
        }
    }
}

TEST(RouteForms, VaporClosuresAndPathsInPieces) {
    EXPECT_EQ(served({{"routes.swift", "func load() {}\n"
                                       "func routes(_ app: Application) {\n"
                                       "  app.get(\"health\", use: { _ in load() })\n"
                                       "  app.get(\"users\", \":id\") { req in load() }\n"
                                       "  app.post(\"a\", \"b\", use: load)\n}\n"}}),
              "GET /health -> routes.swift:load\n"
              "GET /users/:id -> routes.swift:load\n"
              "POST /a/b -> routes.swift:load\n");
}

TEST(RouteForms, OnePlaceUnderTwoPrefixesServesUnderBoth) {
    EXPECT_EQ(served({{"src/main.rs",
                       "fn save() {}\nfn app() -> Router {\n"
                       "  Router::new()\n    .nest(\"/a\", api())\n"
                       "    .nest(\"/b\", api())\n}\n"
                       "fn api() -> Router { Router::new().route(\"/in\", put(save)) }\n"}}),
              "PUT /a/in -> src/main.rs:save\nPUT /b/in -> src/main.rs:save\n");
    EXPECT_EQ(served({{"U.java", "@RequestMapping({\"/a\", \"/b\", \"/a\"})\nclass U {\n"
                                 "  @GetMapping(\"/x\") void x() {}\n}\n"}}),
              "GET /a/x -> U.java:U.x\nGET /b/x -> U.java:U.x\n");
}

TEST(RouteForms, AspNetActionTokenIsTheActionsName) {
    EXPECT_EQ(served({{"Users.cs", "[Route(\"api/[controller]/[action]\")]\n"
                                   "public class UsersController {\n"
                                   "  [HttpGet] public void List() {}\n"
                                   "  [HttpPost(\"[action]/{id}\")] public void Save() {}\n}\n"}}),
              "GET /api/Users/List -> Users.cs:UsersController.List\n"
              "POST /api/Users/Save/Save/{id} -> Users.cs:UsersController.Save\n");
}

TEST(RouteForms, AMethodInThePathIsServeMuxsAlone) {
    EXPECT_EQ(served({{"shop/urls.py", "def view(request): pass\n"
                                       "urlpatterns = [path('GET started/', view)]\n"}}),
              "ANY /GET started/ -> shop/urls.py:view\n");
}

TEST(RouteForms, ARouterReachedByOptionalChaining) {
    for (const std::string file : {"a.js", "a.ts", "a.tsx"}) {
        EXPECT_EQ(served({{file, "function show() {}\nrouter?.get('/x', show);\n"}}),
                  "GET /x -> " + file + ":show\n");
    }
}

TEST(RouteForms, AClassConstantOtherThanClassNamesNoController) {
    EXPECT_EQ(served({{"routes/web.php", "<?php\nclass C {\n  const HANDLER = 'x';\n"
                                         "  public function __invoke() {}\n}\n"
                                         "Route::get('/x', C::HANDLER);\n"
                                         "Route::get('/y', [C::HANDLER, 'show']);\n"
                                         "Route::get('/z', C::class);\n"}}),
              "GET /x\nGET /y\nGET /z -> routes/web.php:C::__invoke\n");
}

TEST(RouteForms, AKeywordPathAfterOtherArguments) {
    EXPECT_EQ(served({{"api.py", "@app.route(methods=['POST'], rule='/x')\ndef x(): pass\n"}}),
              "POST /x -> api.py:x\n");
    EXPECT_EQ(
        served({{"items.py", "@router.get(summary='s', path='/items')\ndef items(): pass\n"}}),
        "GET /items -> items.py:items\n");
}

TEST(RouteForms, OnlyAspNetFillsItsTokens) {
    EXPECT_EQ(served({{"a.py", "@app.get('/[action]')\ndef show(): pass\n"}}),
              "GET /[action] -> a.py:show\n");
}

TEST(RouteForms, ServeMuxTakesAnyMethodToken) {
    EXPECT_EQ(served({{"main.go", "package main\nfunc tunnel(w W, r R) {}\n"
                                  "func main() {\n  mux.HandleFunc(\"CONNECT /tunnel\", tunnel)\n"
                                  "  mux.HandleFunc(\"TRACE /t\", tunnel)\n"
                                  "  mux.HandleFunc(\"PROPFIND /dav\", tunnel)\n"
                                  "  mux.HandleFunc(`GET\t/tab`, tunnel)\n"
                                  "  mux.HandleFunc(\"PATCH api.example.com/h\", tunnel)\n"
                                  "  r.GET(\"/a b\", tunnel)\n}\n"}}),
              "CONNECT /tunnel -> main.go:tunnel\nGET /a b -> main.go:tunnel\n"
              "GET /tab -> main.go:tunnel\n"
              "PATCH api.example.com/h -> main.go:tunnel\nPROPFIND /dav -> main.go:tunnel\n"
              "TRACE /t -> main.go:tunnel\n");
}

TEST(RouteForms, LaravelControllersOnlyWhereARouteTakesOne) {
    EXPECT_EQ(served({{"routes/web.php",
                       "<?php\nclass C {\n  public function show() {}\n}\n"
                       "Route::view('/x', 'welcome', [C::class, 'show']);\n"
                       "Route::resource('users', Config::CONTROLLER)->only(['index']);\n"}}),
              "GET /users\nGET /x\n");
}

} // namespace
