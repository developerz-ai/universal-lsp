// Rails' `routes.draw` (extract/rails_routes.cpp) where what a line says is only
// partly read: a target, a controller, a path or a list of actions only running
// it names gives the route without a handler, or no route where its path is not
// known. Never a handler the line does not name.
#include "routes_served.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;

using test::Files;
using test::served;

const std::string kPages = "class PagesController\n  def about; end\n  def a; end\nend\n";
const std::string kUsers = "class UsersController\n  def index; end\n  def show; end\nend\n";

std::string draw(const std::string& lines) {
    return "Rails.application.routes.draw do\n" + lines + "end\n";
}

TEST(RailsRoutes, AnAbsoluteControllerIsNoNamespaces) {
    EXPECT_EQ(served({{"app/pages_controller.rb", kPages},
                      {"config/routes.rb", draw("  namespace :admin do\n"
                                                "    get 'about', to: '/pages#about'\n"
                                                "    get 'a', controller: '/pages', action: :a\n"
                                                "  end\n")}}),
              "GET /admin/a ~ app/pages_controller.rb:PagesController::a\n"
              "GET /admin/about ~ app/pages_controller.rb:PagesController::about\n");
}

TEST(RailsRoutes, ATargetOnlyRunningItSaysGivesTheRouteAlone) {
    EXPECT_EQ(served({{"app/pages_controller.rb", kPages},
                      {"config/routes.rb", draw("  root to: proc { |env| [200, {}, ['ok']] }\n"
                                                "  get '/old' => redirect('/new')\n"
                                                "  get '/r', to: redirect('/new')\n")}}),
              "GET /\nGET /old\nGET /r\n");
    EXPECT_EQ(served({{"config/routes.rb", draw("  root to: redirect('/new')\n")}}), "GET /\n");
}

TEST(RailsRoutes, AControllerOnlyRunningItNamesServesNothingKnown) {
    EXPECT_EQ(served({{"app/pages_controller.rb", kPages},
                      {"config/routes.rb",
                       draw("  controller :pages do\n"
                            "    get '/a', controller: pick_controller(), action: :a\n"
                            "    get '/b', action: :a\n"
                            "  end\n"
                            "  resources :users, controller: pick(), only: [:index]\n"
                            "  scope module: pick() do\n    get '/m', to: 'pages#a'\n  end\n"
                            "  controller pick() do\n    get '/c', action: :a\n  end\n")}}),
              "GET /a\n"
              "GET /b ~ app/pages_controller.rb:PagesController::a\n"
              "GET /c\n"
              "GET /m\n"
              "GET /users\n");
}

TEST(RailsRoutes, AnEmptyListOfActionsIsNoneHoweverItIsSpelled) {
    for (const std::string only : {"[]", "%i[]", "%w[]", ":none", "[ # all of them\n  ]"}) {
        SCOPED_TRACE(only);
        EXPECT_EQ(served({{"app/users_controller.rb", kUsers},
                          {"config/routes.rb", draw("  resources :users, only: " + only + "\n")}}),
                  "");
    }
    // A list only running it says: which routes it makes is not known.
    EXPECT_EQ(served({{"app/users_controller.rb", kUsers},
                      {"config/routes.rb", draw("  resources :users, only: ACTIONS\n"
                                                "  resources :users, except: [:index, more]\n")}}),
              "");
}

TEST(RailsRoutes, AResourcesParameterIsItsOwnNotTheScopes) {
    EXPECT_EQ(
        served({{"app/users_controller.rb", kUsers},
                {"config/routes.rb", draw("  scope '/accounts/:id' do\n"
                                          "    resources :users, param: :slug, only: [:show]\n"
                                          "    resource :profile, only: [:show]\n"
                                          "  end\n")}}),
        "GET /accounts/:id/profile\n"
        "GET /accounts/:id/users/:slug ~ app/users_controller.rb:UsersController::show\n");
}

TEST(RailsRoutes, APathOnlyRunningItSaysHidesWhatIsUnderIt) {
    EXPECT_EQ(
        served({{"app/pages_controller.rb", kPages},
                {"config/routes.rb",
                 draw("  scope path: \"/#{tenant}\" do\n    get '/x', to: 'pages#a'\n  end\n"
                      "  namespace :admin, path: base do\n    get '/y', to: 'pages#a'\n  end\n"
                      "  resources :users, path: \"u#{1}\", only: [:index] do\n"
                      "    get :z, on: :collection\n  end\n"
                      "  resources :users, param: key, only: [:show]\n")}}),
        "");
}

TEST(RailsRoutes, OnlyARoutersDrawIsRead) {
    const Files canvas = {{"app/pages_controller.rb", kPages},
                          {"lib/canvas.rb", "canvas.draw do\n  get '/palette'\nend\n"
                                            "draw do\n  get '/x', to: 'pages#a'\nend\n"}};
    EXPECT_EQ(served(canvas), "");
    EXPECT_EQ(served({{"app/pages_controller.rb", kPages},
                      {"config/routes.rb",
                       "MyApp::Application.routes.draw do\n  get '/a', to: 'pages#a'\nend\n"
                       "routes.draw do\n  get '/b', to: 'pages#a'\nend\n"}}),
              "GET /a ~ app/pages_controller.rb:PagesController::a\n"
              "GET /b ~ app/pages_controller.rb:PagesController::a\n");
}

TEST(RailsRoutes, NestedResourcesOfSeveralNamesGrowWithTheFileNotItsPower) {
    // Each level names three resources: read once per name, level 8 alone is
    // 3^8 routes. Each block is read a bounded number of times, so what a file
    // gives grows with its lines.
    std::string lines;
    std::string ends;
    for (int level = 0; level < 8; ++level) {
        const auto n = std::to_string(level);
        lines += "resources :a" + n + ", :b" + n + ", :c" + n + ", only: [:index] do\n";
        ends += "end\n";
    }
    const auto out = served({{"config/routes.rb", draw(lines + ends)}});
    EXPECT_LE(std::ranges::count(out, '\n'), 64 * 3 * 8);
    // Two levels of two: every pairing, as Rails draws them.
    EXPECT_EQ(served({{"config/routes.rb", draw("resources :a, :b, only: [] do\n"
                                                "  resources :c, :d, only: [:index]\nend\n")}}),
              "GET /a/:a_id/c\nGET /a/:a_id/d\nGET /b/:b_id/c\nGET /b/:b_id/d\n");
}

} // namespace
