// Routes (extract/routes.hpp): what each framework's way of registering one
// says it serves, and the function that does. One project per framework; every
// edge out of a route is listed, so a wrong one fails as a missing one does.
#include "analysis/extract/vocabulary.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;

const std::string& methods() {
    static const std::string all = " GET POST PUT PATCH DELETE ANY GET|POST PATCH|PUT PUT|PATCH ";
    return all;
}

/// The edges out of routes, as `GET /users -> file:target`, ` ~ ` for a
/// heuristic one and ` ? ` for a candidate; a route with none alone.
std::string served(const Files& files) {
    graph::CodeGraph g(test::kFixtureRoot);
    test::load(g, files);
    std::map<std::string, std::string> routes; // of every file: name -> its edges
    for (const auto& [path, text] : files) {
        const auto id = g.resolver().find(path);
        if (!id) {
            continue;
        }
        const auto& facts = g.resolver().surface(*id);
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.defs.kind[d] == extract::DefKind::route) {
                routes.emplace(std::string(facts.str(facts.defs.name[d])), "");
            }
        }
    }
    for (const auto& line : g.dump_edges()) {
        const auto kind = line.find(" -calls");
        const auto from = line.find(':');
        if (kind == std::string::npos || from > kind) {
            continue;
        }
        const auto name = line.substr(from + 1, kind - from - 1);
        const auto method = name.substr(0, name.find(' '));
        if (methods().find(" " + method + " ") == std::string::npos) {
            continue;
        }
        const bool candidate = line.find("calls_candidate") != std::string::npos;
        const bool heuristic = line.find("[heuristic]") != std::string::npos;
        routes[name] += std::string(candidate   ? " ? "
                                    : heuristic ? " ~ "
                                                : " -> ") +
                        line.substr(line.find("]-> ") + 4);
    }
    std::string out;
    for (const auto& [name, to] : routes) {
        out += name + to + "\n";
    }
    return out;
}

TEST(Routes, Express) {
    EXPECT_EQ(
        served({{"src/app.ts", "import { auth } from './auth';\n"
                               "import * as users from './users';\n"
                               "import { create } from './users';\n"
                               "const app = express(); const router = express.Router();\n"
                               "app.get('/users/:id', auth, users.show);\n"
                               "router.route('/items').get(users.show).post(create);\n"
                               "app.use('/api', router);\n"
                               "app.post('/inline', async (req, res) => { create(); });\n"
                               "app.put('/wrapped', wrap(create));\n"
                               "const function_of_mine = 1;\n"
                               "api.get('/client-call', options);\n"
                               "client.get('/elsewhere', create);\n"
                               "app.get('setting');\n"},
                {"src/auth.ts", "export function auth() {}\n"},
                {"src/users.ts", "export function show() {}\nexport function create() {}\n"}}),
        "GET /api/items -> src/users.ts:show\n"
        "GET /users/:id -> src/auth.ts:auth -> src/users.ts:show\n"
        "POST /api/items -> src/users.ts:create\n"
        "POST /inline -> src/users.ts:create\n"
        "PUT /wrapped -> src/users.ts:create\n");
}

TEST(Routes, AParameterIsNotTheFunctionOfItsName) {
    EXPECT_EQ(served({{"a.ts", "function show() {}\n"
                               "function add(app, show) { app.get('/x', show); }\n"}}),
              "GET /x\n");
    EXPECT_EQ(served({{"a.go", "package a\nfunc conf() {}\n"
                               "func add(conf int) { r.GET(\"/x\", build(conf)) }\n"}}),
              "GET /x\n");
    EXPECT_EQ(
        served({{"a.rs", "fn show() {}\n"
                         "fn add(show: H) -> R { Router::new().route(\"/x\", get(show)) }\n"}}),
        "GET /x\n");
    EXPECT_EQ(
        served({{"a.py", "def show(): pass\ndef add(app, show):\n"
                         "    app.add_api_route('/x', show)\n"
                         "def two(app):\n    show = make()\n    app.add_api_route('/y', show)\n"
                         "def three(app):\n    def inner(): pass\n"
                         "    app.add_api_route('/z', inner)\n"}}),
        "ANY /x\nANY /y\nANY /z -> a.py:three.inner\n");
    EXPECT_EQ(
        served({{"A.cs", "static class P { static void Show() {}\n"
                         "  static void A(Func<int> Show) { app.MapGet(\"/x\", Show); } }\n"}}),
        "GET /x\n");
    EXPECT_EQ(served({{"a.lua", "local function show() end\n"
                                "local function add(app, show) app:get(\"/x\", show) end\n"}}),
              "GET /x\n");
}

TEST(Routes, NestJs) {
    const std::string source = "@Controller('users')\n"
                               "export class UsersController {\n"
                               "  constructor(private readonly store: Store) {}\n"
                               "  @Get(':id') @UseGuards(Auth) show(@Param('id') id: string) {}\n"
                               "  @Post() create() {}\n"
                               "  helper() {}\n"
                               "}\n";
    const std::string expected = "GET /users/:id -> src/u.ts:UsersController.show\n"
                                 "POST /users -> src/u.ts:UsersController.create\n";
    EXPECT_EQ(served({{"src/u.ts", source}}), expected);
}

TEST(Routes, FastApiFlaskAndDjango) {
    EXPECT_EQ(served({{"api.py", "from fastapi import APIRouter, FastAPI\n"
                                 "app = FastAPI()\n"
                                 "router = APIRouter(prefix='/users', tags=['x'])\n"
                                 "@router.get('/{id}', response_model=None)\n"
                                 "async def show(id): return load(id)\n"
                                 "@router.post('')\n"
                                 "def create(): pass\n"
                                 "app.include_router(router, prefix='/api')\n"
                                 "def load(id): pass\n"
                                 "app.add_api_route('/late', load, methods=['GET'])\n"}}),
              "ANY /late -> api.py:load\n"
              "GET /api/users/{id} -> api.py:show\n"
              "POST /api/users -> api.py:create\n");
    EXPECT_EQ(served({{"web.py", "bp = Blueprint('x', __name__, url_prefix='/shop')\n"
                                 "@bp.route('/items')\n@login\ndef items(): pass\n"
                                 "@bp.route('/buy', methods=['GET', 'POST'])\ndef buy(): pass\n"
                                 "@mock.patch('a.b')\ndef test_it(): pass\n"}}),
              "GET /shop/items -> web.py:items\n"
              "GET|POST /shop/buy -> web.py:buy\n");
    EXPECT_EQ(served({{"shop/views.py", "def index(request): pass\nclass Item:\n  pass\n"},
                      {"shop/urls.py", "from . import views\n"
                                       "urlpatterns = [\n"
                                       "  path('', views.index, name='index'),\n"
                                       "  path('items/<int:id>/', views.Item.as_view()),\n"
                                       "  path('blog/', include('blog.urls')),\n"
                                       "]\n"
                                       "other = [path('x/', views.index)]\n"}}),
              "ANY / -> shop/views.py:index\n"
              "ANY /items/<int:id>/ -> shop/views.py:Item\n");
}

TEST(Routes, Go) {
    EXPECT_EQ(
        served({{"go.mod", "module shop\n"},
                {"main.go", "package main\n"
                            "type Server struct{}\n"
                            "func (s *Server) show() {}\n"
                            "func list() {}\nfunc auth() {}\nfunc load() {}\n"
                            "func routes(s *Server) {\n"
                            "  mux.HandleFunc(\"GET /plain/{id}\", s.show)\n"
                            "  mux.Handle(\"/handled\", http.HandlerFunc(list))\n"
                            "  r.HandleFunc(\"/both\", list).Methods(\"GET\", http.MethodPost)\n"
                            "  api := r.Group(\"/api\")\n"
                            "  v1 := api.Group(\"/v1\")\n"
                            "  v1.GET(\"/items\", auth, list)\n"
                            "  r.Route(\"/chi\", func(r chi.Router) { r.Get(\"/\", list) })\n"
                            "  r.Mount(\"/admin\", admin())\n"
                            "  r.POST(\"/inline\", func(c *gin.Context) { load() })\n"
                            "  client.Get(\"/no\", list)\n"
                            "}\n"
                            "func admin() http.Handler {\n  r := chi.NewRouter()\n"
                            "  r.Delete(\"/{id}\", list)\n  return r\n}\n"}}),
        "ANY /handled -> main.go:list\n"
        "DELETE /admin/{id} -> main.go:list\n"
        "GET /api/v1/items -> main.go:auth -> main.go:list\n"
        "GET /chi -> main.go:list\n"
        "GET /plain/{id} -> main.go:Server.show\n"
        "GET|POST /both -> main.go:list\n"
        "POST /inline -> main.go:load\n");
}

TEST(Routes, SpringAndJaxRs) {
    const std::string spring =
        "@RequestMapping(\"/api\")\nclass Users {\n"
        "  @GetMapping(\"/users/{id}\") public User show() { return null; }\n"
        "  @RequestMapping(value = {\"/a\", \"/b\"}, method = RequestMethod.POST, produces = "
        "\"t\")\n"
        "  void two() {}\n"
        "  @DeleteMapping void drop() {}\n"
        "  @Override void no() {}\n}\n"
        "interface Client { @GetMapping(\"/remote\") User get(); }\n";
    EXPECT_EQ(served({{"src/Users.java", spring}}),
              "DELETE /api -> src/Users.java:Users.drop\n"
              "GET /api/users/{id} -> src/Users.java:Users.show\n"
              "POST /api/a -> src/Users.java:Users.two\n"
              "POST /api/b -> src/Users.java:Users.two\n");
    EXPECT_EQ(served({{"src/R.java", "@Path(\"/shop\")\npublic class R {\n"
                                     "  @GET @Path(\"/{id}\") @Produces(\"x\") public X one() {}\n"
                                     "  @Path(\"late\") @POST public X two() {}\n"
                                     "  @GET public X all() {}\n"
                                     "  @Path(\"sub\") public Sub sub() {}\n}\n"}}),
              "GET /shop -> src/R.java:R.all\n"
              "GET /shop/{id} -> src/R.java:R.one\n"
              "POST /shop/late -> src/R.java:R.two\n");
}

TEST(Routes, Kotlin) {
    EXPECT_EQ(
        served({{"Users.kt", "@RequestMapping(\"/api\")\nclass Users {\n"
                             "  @GetMapping(\"/users/{id}\") fun show() {}\n"
                             "  @PostMapping fun make() {}\n"
                             "  @RequestMapping(path = [\"/a\"], method = [RequestMethod.PUT])\n"
                             "  fun a() {}\n}\n"
                             "@Path(\"/shop\")\nclass Shop {\n"
                             "  @GET @Path(\"/{id}\") fun one() {}\n}\n"}}),
        "GET /api/users/{id} -> Users.kt:Users.show\n"
        "GET /shop/{id} -> Users.kt:Shop.one\n"
        "POST /api -> Users.kt:Users.make\n"
        "PUT /api/a -> Users.kt:Users.a\n");
    EXPECT_EQ(served({{"App.kt", "fun load() {}\n"
                                 "fun Application.module() {\n  routing {\n"
                                 "    route(\"/users\") {\n"
                                 "      get(\"/{id}\") { load() }\n"
                                 "      post { load() }\n    }\n  }\n"
                                 "  other.get(\"/no\") { load() }\n"
                                 "  get { load() }\n}\n"}}),
              "GET /users/{id} -> App.kt:load\n"
              "POST /users -> App.kt:load\n");
}

TEST(Routes, AspNetCore) {
    EXPECT_EQ(served({{"Users.cs",
                       "[Route(\"api/[controller]\")]\npublic class UsersController {\n"
                       "  [HttpGet(\"{id}\")] public User Show() { return null; }\n"
                       "  [HttpPost]\n  [Route(\"new\")]\n  public User Make() { return null; }\n"
                       "  [HttpDelete(\"/raw\")] public void Drop() {}\n"
                       "  [HttpPut] public void Put() {}\n}\n"
                       "static class Program {\n  static void List() {}\n  static void Load() {}\n"
                       "  static void Main() {\n"
                       "    app.MapGet(\"/plain\", List);\n"
                       "    var g = app.MapGroup(\"/items\");\n"
                       "    g.MapPost(\"/\", (int x) => Load());\n  }\n}\n"}}),
              "DELETE /raw -> Users.cs:UsersController.Drop\n"
              "GET /api/Users/{id} -> Users.cs:UsersController.Show\n"
              "GET /plain -> Users.cs:Program.List\n"
              "POST /api/Users/new -> Users.cs:UsersController.Make\n"
              "POST /items -> Users.cs:Program.Load\n"
              "PUT /api/Users -> Users.cs:UsersController.Put\n");
}

TEST(Routes, Rust) {
    EXPECT_EQ(
        served({{"Cargo.toml", "[package]\nname = \"shop\"\n"},
                {"src/main.rs", "mod users;\nasync fn show() {}\nasync fn save() {}\nfn load() {}\n"
                                "fn app() -> Router {\n"
                                "  Router::new()\n"
                                "    .route(\"/a\", get(show).post(users::create))\n"
                                "    .route(\"/b\", axum::routing::get(|| async { load() }))\n"
                                "    .nest(\"/api\", api())\n}\n"
                                "fn api() -> Router { Router::new().route(\"/in\", put(save)) }\n"
                                "#[get(\"/users/{id}\")]\n#[instrument]\nasync fn one() {}\n"
                                "fn cfg(c: &mut C) { c.route(\"/w\", web::delete().to(save)); }\n"},
                {"src/users.rs", "pub async fn create() {}\n"}}),
        "DELETE /w -> src/main.rs:save\n"
        "GET /a -> src/main.rs:show\n"
        "GET /b -> src/main.rs:load\n"
        "GET /users/{id} -> src/main.rs:one\n"
        "POST /a -> src/users.rs:create\n"
        "PUT /api/in -> src/main.rs:save\n");
}

TEST(Routes, LapisAndVapor) {
    EXPECT_EQ(served({{"app.lua", "local function show() end\nlocal function load() end\n"
                                  "app:get(\"/users/:id\", show)\n"
                                  "app:match(\"user\", \"/named\", function(self) load() end)\n"
                                  "app:get(\"setting\")\n"}}),
              "ANY /named -> app.lua:load\n"
              "GET /users/:id -> app.lua:show\n");
    EXPECT_EQ(served({{"routes.swift", "func show() {}\nfunc load() {}\n"
                                       "func routes(_ app: Application) {\n"
                                       "  app.get(\"health\") { req in load() }\n"
                                       "  app.post(\"made\", use: show)\n"
                                       "  app.get(\"users\", \":id\") { req in load() }\n}\n"}}),
              "GET /health -> routes.swift:load\n"
              "POST /made -> routes.swift:show\n");
}

TEST(Routes, LaravelAndSymfony) {
    const std::string controllers =
        "<?php\nnamespace App\\Http;\n"
        "class UserController { function show() {} function index() {} }\n";
    const std::string ping = "<?php\nnamespace App\\Http;\n"
                             "class Ping { function __invoke() {} }\n";
    const std::string composer = "{\"autoload\": {\"psr-4\": {\"App\\\\\": \"app/\"}}}";
    EXPECT_EQ(
        served({{"composer.json", composer},
                {"app/Http/UserController.php", controllers},
                {"app/Http/Ping.php", ping},
                {"routes/web.php",
                 "<?php\nuse App\\Http\\UserController;\nuse App\\Http\\Ping;\n"
                 "Route::get('/users/{id}', [UserController::class, 'show']);\n"
                 "Route::get('/old', 'UserController@show')->name('old');\n"
                 "Route::middleware('auth')->get('/ping', Ping::class);\n"
                 "Route::prefix('admin')->group(function () {\n"
                 "  Route::post('/x', function () { helper(); });\n});\n"
                 "Route::prefix('a')->get('/b', [UserController::class, 'index']);\n"
                 "Route::prefix('a')->name('x')->get('/c', [UserController::class, 'index']);\n"
                 "Route::controller(UserController::class)->group(function () {\n"
                 "  Route::get('/list', 'index');\n});\n"
                 "Route::match(['get', 'post'], '/m', [UserController::class, 'index']);\n"
                 "Route::resource('users', UserController::class)->only(['index', 'show']);\n"
                 "function helper() {}\n"}}),
        "GET /a/b -> app/Http/UserController.php:App\\Http::UserController::index\n"
        "GET /a/c -> app/Http/UserController.php:App\\Http::UserController::index\n"
        "GET /list -> app/Http/UserController.php:App\\Http::UserController::index\n"
        "GET /old ~ app/Http/UserController.php:App\\Http::UserController::show\n"
        "GET /ping -> app/Http/Ping.php:App\\Http::Ping::__invoke\n"
        "GET /users -> app/Http/UserController.php:App\\Http::UserController::index\n"
        "GET /users/{id} -> app/Http/UserController.php:App\\Http::UserController::show\n"
        "GET /users/{user} -> app/Http/UserController.php:App\\Http::UserController::show\n"
        "GET|POST /m -> app/Http/UserController.php:App\\Http::UserController::index\n"
        "POST /admin/x -> routes/web.php:helper\n");
    EXPECT_EQ(served({{"C.php", "<?php\n#[Route('/shop')]\nclass C {\n"
                                "  #[Route('/{id}', name: 'one', methods: ['GET'])]\n"
                                "  public function one() {}\n"
                                "  #[Route(path: '/all')]\n  public function all() {}\n}\n"}}),
              "ANY /shop/all -> C.php:C::all\nGET /shop/{id} -> C.php:C::one\n");
}

TEST(Routes, Phoenix) {
    EXPECT_EQ(served({{"lib/router.ex", "defmodule MyWeb.Router do\n"
                                        "  scope \"/api\", MyWeb do\n"
                                        "    pipe_through :api\n"
                                        "    get \"/users/:id\", UserController, :show\n"
                                        "    resources \"/posts\", PostController, only: [:index]\n"
                                        "  end\nend\n"},
                      {"lib/user.ex", "defmodule MyWeb.UserController do\n"
                                      "  def show(conn, _), do: conn\nend\n"
                                      "defmodule Other.UserController do\n"
                                      "  def show(conn, _), do: conn\nend\n"},
                      {"lib/post.ex", "defmodule MyWeb.PostController do\n"
                                      "  def index(conn, _), do: conn\nend\n"}}),
              "GET /api/posts -> lib/post.ex:MyWeb.PostController.index\n"
              "GET /api/users/:id -> lib/user.ex:MyWeb.UserController.show\n");
}

TEST(Routes, Rails) {
    EXPECT_EQ(
        served(
            {{"app/controllers/users_controller.rb",
              "class UsersController\n  def index; end\n  def show; end\n  def stats; end\nend\n"},
             {"app/controllers/api/users_controller.rb",
              "module Api\n  class UsersController\n    def show; end\n  end\nend\n"},
             {"app/controllers/pages_controller.rb",
              "class PagesController\n  def home; end\n  def about; end\nend\n"},
             {"app/controllers/sessions_controller.rb",
              "class SessionsController\n  def create; end\nend\n"},
             {"config/routes.rb", "Rails.application.routes.draw do\n"
                                  "  root 'pages#home'\n"
                                  "  get '/about', to: 'pages#about'\n"
                                  "  get '/old' => 'pages#about'\n"
                                  "  match '/any', to: 'pages#home', via: [:get, :post]\n"
                                  "  resources :users, only: %i[index show] do\n"
                                  "    get :stats, on: :member\n"
                                  "    collection { get :index }\n"
                                  "  end\n"
                                  "  resource :session, only: :create\n"
                                  "  namespace :api do\n"
                                  "    resources :users, only: [:show]\n"
                                  "  end\n"
                                  "  scope path: 'x', module: 'api' do\n"
                                  "    get 'u', to: 'users#show'\n"
                                  "  end\n"
                                  "  mount Sidekiq::Web => '/sidekiq'\n"
                                  "end\n"}}),
        "GET / ~ app/controllers/pages_controller.rb:PagesController::home\n"
        "GET /about ~ app/controllers/pages_controller.rb:PagesController::about\n"
        "GET /api/users/:id ~ app/controllers/api/users_controller.rb:Api::UsersController::show\n"
        "GET /old ~ app/controllers/pages_controller.rb:PagesController::about\n"
        "GET /users ~ app/controllers/users_controller.rb:UsersController::index\n"
        "GET /users/:id ~ app/controllers/users_controller.rb:UsersController::show\n"
        "GET /users/:id/stats ~ app/controllers/users_controller.rb:UsersController::stats\n"
        "GET /users/index ~ app/controllers/users_controller.rb:UsersController::index\n"
        "GET /x/u ~ app/controllers/api/users_controller.rb:Api::UsersController::show\n"
        "GET|POST /any ~ app/controllers/pages_controller.rb:PagesController::home\n"
        "POST /session ~ app/controllers/sessions_controller.rb:SessionsController::create\n");
}

TEST(Routes, RailsEnginesEmptyListsAndReopenedClasses) {
    EXPECT_EQ(
        served({{"app/users_controller.rb", "class UsersController\n  def index; end\nend\n"},
                {"admin/users_controller.rb",
                 "module Admin\n  class UsersController\n    def show; end\n  end\nend\n"},
                {"admin/more.rb",
                 "module Admin\n  class UsersController\n    module Inner; end\n  end\nend\n"},
                {"admin/routes.rb", "Admin::Engine.routes.draw do\n"
                                    "  get 'one', to: 'users#show'\n"
                                    "  get 'list', to: 'users#index'\nend\n"},
                {"config/routes.rb", "Rails.application.routes.draw do\n"
                                     "  resources :users, only: [] do\n"
                                     "    collection { get :index }\n  end\n"
                                     "  get 'p', to: proc { 1 }\n"
                                     "  namespace :users do\n    post :index\n  end\nend\n"}}),
        "GET /list\n"
        "GET /one ~ admin/users_controller.rb:Admin::UsersController::show\n"
        "GET /p\n"
        "GET /users/index ~ app/users_controller.rb:UsersController::index\n"
        "POST /users/index ~ app/users_controller.rb:UsersController::index\n");
}

TEST(Routes, Sinatra) {
    EXPECT_EQ(served({{"app.rb", "class App < Sinatra::Base\n"
                                 "  get '/users/:id' do\n    fetch_user(1)\n  end\n"
                                 "  def fetch_user(id); end\nend\n"
                                 "get '/in-a-test'\n"}}),
              "GET /users/:id -> app.rb:App::fetch_user\n");
}

TEST(Routes, AHandlerMovedToAnotherFileIsFoundAgain) {
    graph::CodeGraph g(test::kFixtureRoot);
    const std::string routes = "Rails.application.routes.draw do\n  get 'a', to: 'pages#a'\nend\n";
    const std::string pages = "class PagesController\n  def a; end\nend\n";
    test::load(g, {{"config/routes.rb", routes}, {"app/one.rb", pages}});
    g.remove("app/one.rb");
    (void)g.settle();
    EXPECT_EQ(test::reference_edges(g).find("GET /a -calls"), std::string::npos);
    test::feed(g, "lib/two.rb", pages);
    (void)g.settle();
    EXPECT_NE(test::reference_edges(g).find(
                  "config/routes.rb:GET /a -calls[heuristic]-> lib/two.rb:PagesController::a"),
              std::string::npos)
        << test::reference_edges(g);
}

TEST(Routes, WhatIsWrittenInARouteKeepsItsName) {
    const auto f = test::extract("typescript", "app.get('/x', () => { function inner() {} });\n");
    const auto inner = test::find_def(f, "inner");
    ASSERT_NE(inner, extract::kNone) << "not named after the route it is in";
    EXPECT_EQ(f.defs.kind[f.defs.parent[inner]], extract::DefKind::route);
}

} // namespace
