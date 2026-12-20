// What each framework serves where its own rules decide it: Rails' shallow and
// irregular names, mounts in two places, a group chained on a group, a template
// that bypasses the prefix for itself alone, a comment or an array where an
// argument stands. Where the source does not say what serves a route, it stands
// alone; never a handler the framework would not call.
#include "routes_served.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

using test::served;

const std::string kPages = "class PagesController\n  def a; end\nend\n";

std::string draw(const std::string& lines) {
    return "Rails.application.routes.draw do\n" + lines + "end\n";
}

TEST(RouteFrameworks, RailsReadsNoMethodItDefinesButDoesNotCall) {
    EXPECT_EQ(
        served({{"app/pages_controller.rb", kPages},
                {"config/routes.rb", draw("  def extra\n    get '/extra', to: 'pages#a'\n  end\n"
                                          "  def self.more\n    get '/more', to: 'pages#a'\n"
                                          "  end\n  get '/b', to: 'pages#a'\n")}}),
        "GET /b ~ app/pages_controller.rb:PagesController::a\n");
}

// A lambda, like a method, only defines what may run: nothing in it is a route.
TEST(RouteFrameworks, RailsReadsNoLambdaItDoesNotCall) {
    EXPECT_EQ(served({{"config/routes.rb", draw("  unused = -> { get '/ghost', to: 'pages#a' }\n"
                                                "  also = lambda { get '/gone', to: 'pages#a' }\n"
                                                "  get '/b', to: 'pages#a'\n")}}),
              "GET /b\n");
}

TEST(RouteFrameworks, RailsOnNewIsUnderTheNewPath) {
    EXPECT_EQ(served({{"config/routes.rb", draw("  resources :photos, only: [] do\n"
                                                "    get :preview, on: :new\n"
                                                "    get :all, on: :collection\n"
                                                "    get :one, on: :member\n  end\n")}}),
              "GET /photos/:id/one\nGET /photos/all\nGET /photos/new/preview\n");
    EXPECT_EQ(served({{"config/routes.rb", draw("  resources :photos, only: [] do\n"
                                                "    new do\n      get :preview\n    end\n"
                                                "  end\n")}}),
              "GET /photos/new/preview\n");
}

// `scope only:` / `except:` reach the resources in it, unless one says its own.
TEST(RouteFrameworks, RailsScopedOnlyReachesItsResources) {
    EXPECT_EQ(served({{"config/routes.rb", draw("  scope only: [:index] do\n"
                                                "    resources :photos\n"
                                                "    resources :tags, only: [:show]\n  end\n"
                                                "  scope except: [:index, :show, :new, :edit] do\n"
                                                "    resources :pins\n  end\n")}}),
              "DELETE /pins/:id\nGET /photos\nGET /tags/:id\nPATCH|PUT /pins/:id\n"
              "POST /pins\n");
}

// Shallow members go under Rails' shallow_path: a scope's own
// `shallow_path:`, else its path (a namespace's, or a scope's outside a
// resource). One only running it says hides those members alone.
// A comment before a scope's first argument is no argument: `scope(\n #
// admin\n '/admin')` is the `/admin` scope.
TEST(RouteFrameworks, RailsReadsPastACommentInTheArguments) {
    EXPECT_EQ(served({{"config/routes.rb", draw("  scope(\n    # admin\n    '/admin'\n  ) do\n"
                                                "    get '/x', to: 'pages#x'\n  end\n")}}),
              "GET /admin/x\n");
}

TEST(RouteFrameworks, RailsShallowPathIsItsOwn) {
    EXPECT_EQ(
        served({{"config/routes.rb",
                 draw("  scope shallow_path: 'short' do\n"
                      "    resources :posts, only: [] do\n"
                      "      resources :comments, shallow: true, only: :show\n"
                      "    end\n  end\n"
                      "  scope '/api' do\n    resources :boards, only: [] do\n"
                      "      resources :pins, shallow: true, only: :show\n    end\n  end\n"
                      "  scope '/v2', shallow_path: 'flat' do\n    resources :lists, only: [] do\n"
                      "      resources :cards, shallow: true, only: [:index, :show]\n"
                      "    end\n  end\n"
                      "  scope shallow_path: prefix do\n"
                      "    get '/health', to: 'pages#health'\n"
                      "    resources :books, only: [] do\n"
                      "      resources :pages, shallow: true, only: [:index, :show]\n"
                      "    end\n  end\n")}}),
        "GET /api/pins/:id\nGET /books/:book_id/pages\nGET /flat/cards/:id\nGET /health\n"
        "GET /short/comments/:id\nGET /v2/lists/:list_id/cards\n");
}

TEST(RouteFrameworks, RailsIrregularNamesAreRailsOwn) {
    EXPECT_EQ(
        served({{"app/people_controller.rb", "class PeopleController\n  def show; end\nend\n"},
                {"config/routes.rb", draw("  resources :people, only: [] do\n"
                                          "    resources :posts, only: [:index]\n  end\n"
                                          "  resources :children, only: [] do\n"
                                          "    resources :toys, only: [:index]\n  end\n"
                                          "  resource :person, only: [:show]\n"
                                          "  resources :salespeople, only: [] do\n"
                                          "    resources :leads, only: [:index]\n  end\n"
                                          "  resources :sheep, only: [] do\n"
                                          "    resources :tags, only: [:index]\n  end\n")}}),
        "GET /children/:child_id/toys\n"
        "GET /people/:person_id/posts\n"
        "GET /person ~ app/people_controller.rb:PeopleController::show\n"
        "GET /salespeople/:salesperson_id/leads\n"
        "GET /sheep/:sheep_id/tags\n");
}

TEST(RouteFrameworks, RailsShallowMembersStandAlone) {
    EXPECT_EQ(served({{"config/routes.rb",
                       draw("  namespace :admin do\n"
                            "    resources :posts, only: [], shallow: true do\n"
                            "      resources :comments, only: [:index, :show] do\n"
                            "        resources :likes, only: [:index]\n"
                            "      end\n    end\n  end\n"
                            "  shallow do\n    resources :boards, only: [] do\n"
                            "      resources :pins, only: [:update]\n    end\n  end\n")}}),
              "GET /admin/comments/:comment_id/likes\n"
              "GET /admin/comments/:id\n"
              "GET /admin/posts/:post_id/comments\n"
              "PATCH|PUT /pins/:id\n");
}

TEST(RouteFrameworks, LaravelResourceOfAnUnreadControllerHasNone) {
    EXPECT_EQ(served({{"routes/web.php",
                       "<?php\nclass Fallback {\n  public function index() {}\n}\n"
                       "Route::controller(Fallback::class)->group(function () {\n"
                       "  Route::resource('users', Config::CONTROLLER)->only(['index']);\n"
                       "  Route::get('/f', 'index');\n});\n"}}),
              "GET /f -> routes/web.php:Fallback::index\nGET /users\n");
}

// A convention's action is what the framework calls when the controller has
// it, and nothing when it has not: never a candidate, never a guess at another.
TEST(RouteFrameworks, LaravelResourceActionsLinkOnlyWhatTheControllerHas) {
    EXPECT_EQ(served({{"routes/web.php",
                       "<?php\nclass PhotoController {\n  public function index() {}\n}\n"
                       "Route::resource('photos', PhotoController::class)->only(['index', "
                       "'destroy']);\n"}}),
              "DELETE /photos/{photo}\n"
              "GET /photos ~ routes/web.php:PhotoController::index\n");
}

TEST(RouteFrameworks, LaravelChainedRegistrationsKeepTheirActions) {
    EXPECT_EQ(served({{"routes/web.php",
                       "<?php\nclass C {\n  public function show() {}\n}\n"
                       "Route::middleware('auth')->get('/x', [C::class, 'show']);\n"
                       "Route::prefix('a')->middleware('b')->post('/y', [C::class, 'show']);\n"
                       "Route::middleware('auth')->match(['put'], '/z', [C::class, 'show']);\n"}}),
              "GET /x -> routes/web.php:C::show\nPOST /a/y -> routes/web.php:C::show\n"
              "PUT /z -> routes/web.php:C::show\n");
}

TEST(RouteFrameworks, ARouterMountedTwiceServesUnderBoth) {
    EXPECT_EQ(served({{"api.py", "router = APIRouter()\n@router.get('/items')\ndef items(): pass\n"
                                 "app.include_router(router, prefix='/a')\n"
                                 "app.include_router(router, prefix='/b')\n"}}),
              "GET /a/items -> api.py:items\nGET /b/items -> api.py:items\n");
    for (const std::string file : {"a.js", "a.ts", "a.tsx"}) {
        EXPECT_EQ(served({{file, "function show() {}\nconst router = express.Router();\n"
                                 "router.get('/x', show);\n"
                                 "app.use('/a', router);\napp.use('/b', router);\n"}}),
                  "GET /a/x -> " + file + ":show\nGET /b/x -> " + file + ":show\n")
            << file;
    }
}

TEST(RouteFrameworks, AnAbsoluteTemplateBypassesThePrefixForItselfAlone) {
    EXPECT_EQ(
        served({{"C.cs", "[Route(\"api\")]\npublic class C {\n  [HttpGet]\n"
                         "  [Route(\"/abs\")]\n  [Route(\"rel\")]\n  public void A() {}\n}\n"}}),
        "GET /abs -> C.cs:C.A\nGET /api/rel -> C.cs:C.A\n");
}

TEST(RouteFrameworks, OnlyAspNetReadsATilde) {
    EXPECT_EQ(
        served({{"shop/urls.py", "def view(request): pass\nurlpatterns = [path('~/x', view)]\n"}}),
        "ANY /~/x -> shop/urls.py:view\n");
}

TEST(RouteFrameworks, AGroupChainedOnAGroupGoesBeforeIt) {
    EXPECT_EQ(
        served({{"Program.cs", "static class Program {\n  static void Show() {}\n"
                               "  static void Main() {\n"
                               "    app.MapGroup(\"/api\").Map(\"/legacy\", Show);\n"
                               "    var g = app.MapGroup(\"/g\");\n"
                               "    g.MapGroup(\"/v2\").MapGroup(\"/x\").MapPost(\"/i\", Show);\n"
                               "  }\n}\n"}}),
        "ANY /api/legacy -> Program.cs:Program.Show\n"
        "POST /g/v2/x/i -> Program.cs:Program.Show\n");
    EXPECT_EQ(served({{"main.go", "package main\nfunc show() {}\nfunc main() {\n"
                                  "  r.Group(\"/v1\").GET(\"/x\", show)\n"
                                  "  r.Group(\"/v1\").Group(\"/v2\").POST(\"/y\", show)\n}\n"}}),
              "GET /v1/x -> main.go:show\nPOST /v1/v2/y -> main.go:show\n");
    // Fiber: `Get` on a group made inline.
    EXPECT_EQ(served({{"main.go", "package main\nfunc list() {}\nfunc main() {\n"
                                  "  app.Group(\"/v1\").Get(\"/users\", list)\n}\n"}}),
              "GET /v1/users -> main.go:list\n");
}

// Only ServeMux reads a method from a pattern. A verb's own registration takes
// a path, relative ones too: Gin joins it to its group's, `/` for the root.
TEST(RouteFrameworks, AVerbRegistrationReadsNoMethodFromItsPath) {
    EXPECT_EQ(served({{"main.go", "package main\nfunc show() {}\nfunc main() {\n"
                                  "  r.GET(\"POST /dav\", show)\n"
                                  "  mux.HandleFunc(\"POST /dav\", show)\n"
                                  "  v1 := r.Group(\"/v1\")\n  v1.GET(\"users\", show)\n}\n"}}),
              "GET /POST /dav -> main.go:show\nGET /v1/users -> main.go:show\n"
              "POST /dav -> main.go:show\n");
}

TEST(RouteFrameworks, ExpressCallbackArraysServeTheRoute) {
    for (const std::string file : {"a.js", "a.ts", "a.tsx"}) {
        EXPECT_EQ(served({{file, "function auth() {}\nfunction show() {}\n"
                                 "app.get('/x', [auth, show]);\n"
                                 "app.post('/y', auth, [show]);\n"
                                 "app.route('/z').put([auth, show]);\n"}}),
                  "GET /x -> " + file + ":auth -> " + file + ":show\n" + "POST /y -> " + file +
                      ":auth -> " + file + ":show\n" + "PUT /z -> " + file + ":auth -> " + file +
                      ":show\n")
            << file;
    }
}

TEST(RouteFrameworks, NestControllersOfSeveralPaths) {
    for (const std::string file : {"a.ts", "a.tsx"}) {
        EXPECT_EQ(served({{file, "@Controller(['users', 'members'])\nexport class U {\n"
                                 "  @Get(':id') one() {}\n}\n"}}),
                  "GET /members/:id -> " + file + ":U.one\nGET /users/:id -> " + file + ":U.one\n")
            << file;
    }
}

TEST(RouteFrameworks, KotlinMethodsImportedByName) {
    EXPECT_EQ(served({{"Users.kt", "@RequestMapping(\"/api\")\nclass Users {\n"
                                   "  @RequestMapping(\"/x\", method = [POST]) fun x() {}\n"
                                   "  @RequestMapping(\"/y\", method = PUT) fun y() {}\n}\n"}}),
              "POST /api/x -> Users.kt:Users.x\nPUT /api/y -> Users.kt:Users.y\n");
}

// A comment where an argument stands is no argument, in every language's routes.
TEST(RouteFrameworks, ACommentBeforeThePathHidesNoRoute) {
    for (const std::string file : {"a.js", "a.ts", "a.tsx"}) {
        EXPECT_EQ(served({{file, "function show() {}\napp.get( /* by id */ '/two', show);\n"
                                 "app.route(/* r */ '/r').get(show);\n"}}),
                  "GET /r -> " + file + ":show\nGET /two -> " + file + ":show\n")
            << file;
    }
    EXPECT_EQ(served({{"a.py", "@app.get(  # by id\n    '/two')\ndef two(): pass\n"}}),
              "GET /two -> a.py:two\n");
    EXPECT_EQ(served({{"main.go", "package main\nfunc show() {}\nfunc main() {\n"
                                  "  r.GET(/* c */ \"/two\", show)\n}\n"}}),
              "GET /two -> main.go:show\n");
    EXPECT_EQ(served({{"routes/web.php", "<?php\nclass C {\n  public function show() {}\n}\n"
                                         "Route::get(/* c */ '/two', [C::class, 'show']);\n"}}),
              "GET /two -> routes/web.php:C::show\n");
    EXPECT_EQ(served({{"P.cs", "static class P {\n  static void H() {}\n  static void Main() {\n"
                               "    app.MapGet(/* c */ \"/two\", H);\n  }\n}\n"}}),
              "GET /two -> P.cs:P.H\n");
}

TEST(RouteFrameworks, PythonDecoratorsOfAnyNameOrLine) {
    EXPECT_EQ(served({{"a.py", "@app.get \\\n('/x')\ndef x(): pass\n"}}), "GET /x -> a.py:x\n");
    EXPECT_EQ(served({{"b.py", "@\xe5\xba\x94\xe7\x94\xa8.get(\"/y\")\ndef y(): pass\n"}}),
              "GET /y -> b.py:y\n");
}
} // namespace
