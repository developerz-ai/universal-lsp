import { greet } from "./index.js";

export const LIMIT = 10;
const { version } = LIMIT;
const path = require("path");

export class Counter {
  #count = 0;
  step = 1;

  add() {
    this.#bump();
  }

  #bump() {
    greet(path.sep);
  }
}
