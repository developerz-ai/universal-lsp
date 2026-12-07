import { Store } from "@lib/store";
import { slugify } from "@acme/util";
import { clamp } from "@acme/util/math";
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
    readFile("f");
    missing();
  }
}

function local(): void {}

local();
