// Routes where the source is written to trip a reader up: comments inside the
// syntax, a router's name taken again by another variable, code under a
// condition, nesting deeper than any real file has.
#include "routes_served.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

using test::served;

TEST(RouteEdges, ACommentInAListOfActionsNamesNoneOfThem) {
    const std::string composer = "{\"autoload\": {\"psr-4\": {\"App\\\\\": \"app/\"}}}";
    EXPECT_EQ(served({{"composer.json", composer},
                      {"app/U.php", "<?php\nnamespace App;\n"
                                    "class U { function index() {} function show() {} }\n"},
                      {"routes/web.php",
                       "<?php\nuse App\\U;\n"
                       "Route::resource('users', U::class)->only(['index', /* 'show', */]);\n"}}),
              "GET /users ~ app/U.php:App::U::index\n");
    EXPECT_EQ(served({{"lib/router.ex", "defmodule MyWeb.Router do\n"
                                        "  scope \"/\", MyWeb do\n"
                                        "    resources \"/posts\", PostController,\n"
                                        "      only: [:index, # :show\n      ]\n"
                                        "  end\nend\n"},
                      {"lib/post.ex", "defmodule MyWeb.PostController do\n"
                                      "  def index(c, p), do: c\n  def show(c, p), do: c\nend\n"}}),
              "GET /posts ~ lib/post.ex:MyWeb.PostController.index\n");
    EXPECT_EQ(served({{"app/users_controller.rb",
                       "class UsersController\n  def index; end\n  def show; end\nend\n"},
                      {"config/routes.rb", "Rails.application.routes.draw do\n"
                                           "  resources :users, only: [:index, # :show\n  ]\n"
                                           "end\n"}}),
              "GET /users ~ app/users_controller.rb:UsersController::index\n");
}

TEST(RouteEdges, ACommentBetweenARouterAndItsMethodHidesNoRoute) {
    EXPECT_EQ(served({{"src/users.ts", "export function show() {}\n"},
                      {"src/app.ts", "import { show } from './users';\n"
                                     "router\n  // the one user\n  .get('/one', show);\n"}}),
              "GET /one -> src/users.ts:show\n");
}

TEST(RouteEdges, ACommentBeforeTheFirstArgumentHidesNoRoute) {
    EXPECT_EQ(served({{"src/users.ts", "export function show() {}\n"},
                      {"src/app.ts", "import { show } from './users';\n"
                                     "app.get( /* by id */ '/two', show);\n"}}),
              "GET /two -> src/users.ts:show\n");
}

TEST(RouteEdges, ARouterIsTheVariableItsNameMeansThere) {
    // A parameter in another function, a block that names a group again:
    // each route goes under the group its own name is bound to.
    EXPECT_EQ(served({{"go.mod", "module shop\n"},
                      {"main.go", "package main\n"
                                  "func list() {}\n"
                                  "func setup(r *gin.Engine) {\n"
                                  "  api := r.Group(\"/api\")\n"
                                  "  api.GET(\"/a\", list)\n"
                                  "  {\n"
                                  "    api := api.Group(\"/inner\")\n"
                                  "    api.GET(\"/b\", list)\n"
                                  "  }\n"
                                  "  api.GET(\"/c\", list)\n"
                                  "}\n"
                                  "func other(api *gin.RouterGroup) {\n"
                                  "  api.GET(\"/d\", list)\n"
                                  "}\n"}}),
              "GET /api/a -> main.go:list\n"
              "GET /api/c -> main.go:list\n"
              "GET /api/inner/b -> main.go:list\n"
              "GET /d -> main.go:list\n");
    EXPECT_EQ(served({{"web/api.py", "router = APIRouter(prefix='/shop')\n\n"
                                     "@router.get('/a')\ndef a():\n    pass\n\n"
                                     "def build(router):\n"
                                     "    @router.get('/b')\n    def b():\n        pass\n"}}),
              "GET /b -> web/api.py:build.b\nGET /shop/a -> web/api.py:a\n");
}

TEST(RouteEdges, ARouterMadeOfItselfKeepsWhatWentBefore) {
    EXPECT_EQ(served({{"go.mod", "module shop\n"},
                      {"main.go", "package main\nfunc list() {}\n"
                                  "func setup(r *gin.Engine) {\n"
                                  "  api := r.Group(\"/a\")\n"
                                  "  api = api.Group(\"/b\")\n"
                                  "  api.GET(\"/c\", list)\n}\n"}}),
              "GET /a/b/c -> main.go:list\n");
    // A parameter is its own router: another function's of the same name is
    // not what it was made of.
    EXPECT_EQ(served({{"go.mod", "module shop\n"},
                      {"main.go", "package main\nfunc list() {}\n"
                                  "func setup(r *gin.Engine) {\n"
                                  "  api := r.Group(\"/a\")\n"
                                  "  api.GET(\"/y\", list)\n}\n"
                                  "func other(api *gin.RouterGroup) {\n"
                                  "  api = api.Group(\"/b\")\n"
                                  "  api.GET(\"/x\", list)\n}\n"}}),
              "GET /a/y -> main.go:list\nGET /b/x -> main.go:list\n");
    // Two routers mounted on each other: no one path goes before the route's own.
    EXPECT_EQ(served({{"src/users.ts", "export function show() {}\n"},
                      {"src/app.ts", "import { show } from './users';\n"
                                     "app.use('/x', router);\nrouter.use('/y', app);\n"
                                     "router.get('/z', show);\n"}}),
              "GET /z -> src/users.ts:show\n");
    // A mount outside the cycle still goes before it: only the cyclic way is cut.
    EXPECT_EQ(served({{"src/users.ts", "export function show() {}\n"},
                      {"src/app.ts", "import { show } from './users';\n"
                                     "app.use('/x', router);\nrouter.use('/y', app);\n"
                                     "other.use('/ok', router);\n"
                                     "router.get('/z', show);\n"}}),
              "GET /ok/z -> src/users.ts:show\n");
}

TEST(RouteEdges, ARouteUnderAConditionIsARoute) {
    std::string draw = "Rails.application.routes.draw do\n";
    for (int i = 0; i < 80; ++i) {
        draw += "if a\n";
    }
    draw += "get '/deep', to: 'pages#deep'\n";
    for (int i = 0; i < 80; ++i) {
        draw += "end\n";
    }
    draw += "end\n";
    EXPECT_EQ(served({{"app/pages_controller.rb", "class PagesController\n  def deep; end\nend\n"},
                      {"config/routes.rb", draw}}),
              "GET /deep ~ app/pages_controller.rb:PagesController::deep\n");
}

// What only running it says is not read: no route for a path of that kind, no
// action for a target, not even the one its path would name.
TEST(RouteEdges, InterpolatedRailsStringsAreNotRead) {
    EXPECT_EQ(served({{"app/pages_controller.rb", "class PagesController\n  def a; end\nend\n"},
                      {"config/routes.rb", "Rails.application.routes.draw do\n"
                                           "  get \"/#{x}\", to: 'pages#a'\n"
                                           "  get '/#{plain}', to: 'pages#a'\n"
                                           "  controller :pages do\n"
                                           "    get '/a', to: \"pages##{x}\"\n"
                                           "    get '/b', action: \"#{x}\"\n"
                                           "  end\n"
                                           "end\n"}}),
              "GET /#{plain} ~ app/pages_controller.rb:PagesController::a\nGET /a\nGET /b\n");
}

TEST(RouteEdges, AnEngineIsNamedByItsSyntax) {
    EXPECT_EQ(served({{"admin/users_controller.rb",
                       "module Admin\n  class UsersController\n    def show; end\n  end\nend\n"},
                      {"admin/routes.rb", "Admin::Engine # the admin one\n  .routes.draw do\n"
                                          "  get 'one', to: 'users#show'\nend\n"}}),
              "GET /one ~ admin/users_controller.rb:Admin::UsersController::show\n");
}

} // namespace
