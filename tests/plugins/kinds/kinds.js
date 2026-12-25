// What each construct of JavaScript is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
import { helper } from "./helper.js";

export const LIMIT = 8; // defs: constant LIMIT
let counter = 0; // defs: variable counter
var hoisted; // defs: variable hoisted
const { a, b: renamed } = helper(); // defs: constant a | constant renamed
let [first] = [1]; // defs: variable first

export class Base { // defs: class Base
  static count = 0; // defs: field Base.count
  #secret = 1; // defs: field Base.#secret

  constructor() { // defs: method Base.constructor
    this.name = "base";
  }

  get secret() { // defs: method Base.secret
    return this.#secret;
  }

  static create() { // defs: method Base.create
    return new Base();
  }

  handler = (event) => event; // defs: field Base.handler
}

const Square = class extends Base { // defs: class Square
  area() { // defs: method Square.area
    return counter + first + a + renamed + (hoisted ?? LIMIT);
  }
};
const Same = class Same {}; // defs: class Same

export function total(shapes) { // defs: function total
  const add = (x, y) => x + y; // defs: function total.add
  return shapes.reduce(add, 0);
}

const load = async () => {}; // defs: function load
// A function's own name is seen in it alone: the same one is that definition.
exports.save = function save() {}; // defs: function save
const Row = memo(function Row(props) { // defs: constant Row
  return props;
});

const object = { // defs: constant object
  method() {}, // defs: method object.method
  arrow: () => {}, // defs: method object.arrow
};

module.exports = {
  open() {}, // defs: function open
  close: () => {}, // defs: function close
};
it("opens", () => {}); // defs: function opens
