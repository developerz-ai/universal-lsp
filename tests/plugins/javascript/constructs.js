// Everyday JavaScript: every form a definition, an import or a use takes.
import fs from "node:fs";
import * as path from "node:path";
import Default, { helper, Record as Rec } from "./helper.js";
import "./side-effect.js";
export * from "./shapes.js";
export * as kinds from "./kinds.js";
export { helper as help };

const legacy = require("./legacy");
const { join, resolve: res } = require("node:path");

export const LIMIT = 8;
let counter = 0;
var hoisted;
const { a, b: renamed, ...rest } = helper();
const [first, , third] = [1, 2, 3];

export class Base {
  static count = 0;
  name = "base";
  #secret = 1;

  static {
    Base.count = 1;
  }

  constructor(repo) {
    this.repo = repo;
  }

  get secret() {
    return this.#secret;
  }

  set secret(value) {
    this.#secret = value;
  }

  static create() {
    return new this();
  }

  #hidden() {
    return counter;
  }

  handler = (event) => {
    counter += 1;
  };

  async *rows() {
    yield* this.repo.all();
  }
}

export default class Square extends Base {
  area() {
    return (this.side ?? 0) ** 2;
  }
}

export function total(...shapes) {
  function add(x, y) {
    return x + y;
  }
  const double = (v) => v * 2;
  return shapes.flat().reduce((sum, s) => add(sum, double(s.area())), 0);
}

export const load = async function named(id) {
  const file = path.join(__dirname, `${id}.json`);
  return JSON.parse(fs.readFileSync(file, "utf8"));
};

export function* ids() {
  yield first;
}

function Legacy(name) {
  this.name = name;
}

Legacy.prototype.greet = function () {
  return "hi " + this.name;
};

Legacy.create = (name) => new Legacy(name);

const lazy = () => import("./lazy.js");
const object = {
  method() {
    return third;
  },
  arrow: () => renamed,
  [`computed`]: a,
  shorthand: function () {},
};

module.exports = { total, Legacy };
module.exports.extra = function extra() {};
exports.other = () => res(join("a", "b"));

(function iife() {
  hoisted = legacy;
})();

label: for (const item of rest) {
  try {
    if (!item) continue label;
  } catch (error) {
    console.error(error);
  }
}

export var count = 0;
export let store = helper();
export const { skip, ...others } = object;
const [head, ...tail] = [first, third];
