import { Store } from "./store.js";
import { makeRepo } from "./repo.js";

export class Base {
  name = "base";
  area() {
    return 0;
  }
}

export class Circle extends Base {
  /** @type {Store} */
  store = null;

  constructor(radius) {
    super();
    this.radius = radius;
    this.cache = new Store();
    /** @type {Circle|null} */
    this.next = null;
  }

  /** @returns {Circle} scaled by `by` */
  scaled(by) {
    return this.copy(this.radius * by);
  }

  save() {
    this.store.put(this.name);
    this.cache.put(this.name);
  }

  static unit() {
    return new Circle(1);
  }
}

/**
 * @param {number} n
 * @param {Circle} around a circle
 * @param {{ deep: boolean }} opts
 * @return {Promise<Circle>}
 */
async function build(n, around, opts, label = "x") {
  const c = around.scaled(2);
  return c;
}

const later = (circle) => circle.area();
const u = Circle.unit();
u.save();
const repo = makeRepo();
repo.find("id");
const point = { x: 1, y: "two", nested: { ok: true } };
const flag = point.nested.ok;
const list = [new Circle(1), new Circle(2)];
const first = list[0];
/** @type {Circle} */
let maybe;
maybe?.area();
async function run() {
  const circle = await build(1, u, {});
  circle.area();
}
let either = new Circle(3);
either = new Store();
either.area();
