const express = require("express");
import { query } from "./db.js";

const app = express();
const port = process.env.PORT || 3000;
const secret = process.env["SESSION_SECRET"];

/** Loads one user. */
export async function loadUser(id) {
  return knex("users").where({ id });
}

export class UserRoutes extends Router {
  static mount(router) {
    router.post("/users", loadUser);
  }
}

app.get("/users/:id", async (req, res) => res.json(await loadUser(req.params.id)));
cache.get("not-a-route");

describe("loadUser", () => {
  it("finds a user", () => loadUser(1));
  it.skip("finds nobody", () => {});
});
