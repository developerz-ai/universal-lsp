import fs from "fs";
import { join, resolve as res } from "path";
import * as util from "./util.js";
const lodash = require("lodash");

/**
 * Greets someone.
 */
export async function greet(name) {
  return `hi ${name}`;
}

class Base {}

// A dog.
class Dog extends Base {
  bark() {
    return greet("woof");
  }

  static create() {
    return new Dog();
  }
}

const helper = (x) => join(x, res("."));

let total = 0;
total = helper(util.read(fs));

describe("Dog", () => {
  it("barks", () => {
    Dog.create().bark();
  });
});

export const LIMIT = 10;
const limits = { low: 1, clamp: (n) => Math.min(n, LIMIT) };
const shared = greeterFor("x");

class Counter {
  #count = 0;

  add() {
    const step = 1;
    this.#bump(step);
  }

  #bump(by) {
    this.#count += by;
  }
}
