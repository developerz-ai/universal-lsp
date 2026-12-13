import { readFile } from "fs/promises";
import type { Config } from "./config";

export interface Shape {
  area(): number;
  name: string;
}

export type ShapeList = Shape[];

enum Kind {
  Circle,
  Square,
}

/** A circle. */
export abstract class Base implements Shape {
  abstract area(): number;
  name = "base";
}

export class Circle extends Base {
  private readonly radius: number;

  constructor(radius: number) {
    super();
    this.radius = radius;
  }

  public area(): number {
    return Math.PI * this.radius * this.radius;
  }

  static async load(path: string, config: Config): Promise<Circle> {
    const text = await readFile(path, "utf8");
    return new Circle(Number(text));
  }
}

describe("Circle", () => {
  test("area", () => {
    new Circle(1).area();
  });
});

export const LIMIT = 10 as const;
const limits = { low: 1, clamp: (n: number) => Math.min(n, LIMIT) };
const shared = greeterFor("x");

class Counter {
  #count = 0;

  add() {
    const step = 1;
    this.#bump(step);
  }

  #bump(by: number): void {
    this.#count += by;
  }
}
