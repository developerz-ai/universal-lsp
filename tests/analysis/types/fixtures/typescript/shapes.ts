import { Store } from "./store";
import { makeRepo } from "./repo";

export class Base {
  name = "base";
  area(): number {
    return 0;
  }
}

export class Circle extends Base {
  private radius: number;
  private store: Store;

  constructor(radius: number) {
    super();
    this.radius = radius;
    this.store = new Store();
  }

  scaled(by: number): Circle {
    return new Circle(this.radius * by);
  }

  save(): void {
    this.store.put(this.name);
  }

  static unit() {
    return new Circle(1);
  }
}

function build(n: number, label = "x"): Circle {
  const c = new Circle(n);
  return c.scaled(2);
}

const big = build(3);
big.area();
const u = Circle.unit();
u.save();
const repo = makeRepo();
repo.find("id");
const point = { x: 1, y: "two", nested: { ok: true } };
const flag = point.nested.ok;
const total = point.x * 2 > 1;
const list = [1, 2, 3];
const first = list[0];
let maybe: Circle | undefined = undefined;
maybe?.area();
const fromAny = (null as any).thing;
function identity<T>(value: T): T {
  return value;
}
const same = identity(big);
async function load(): Promise<Circle> {
  return new Circle(4);
}
async function run() {
  const loaded = await load();
  loaded.area();
}
for (const big of [1]) {
  big.toFixed();
}
