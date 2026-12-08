import { Store } from "@lib/store";
import { slugify, titleCase, pad, hidden } from "@acme/util";
import { clamp } from "@acme/util/math";
import { built } from "@acme/built";
import { connect } from "@acme/built/client";
import { helper } from "./helper";
import { readFile } from "fs";

export class App {
  private store: Store;

  constructor() {
    this.store = new Store();
  }

  run(): void {
    const s = new Store();
    s.get("a");
    this.store.put("b");
    helper(slugify("x"), clamp(1));
    titleCase(pad(hidden("y")));
    built();
    connect();
    readFile("f");
    missing();
  }
}

function local(): void {}

local();
