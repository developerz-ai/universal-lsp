// Everyday TypeScript: every form a definition, an import or a use takes.
import fs from "node:fs";
import * as path from "node:path";
import { Repo, type Row, Record as Rec } from "./store";
import type { Kind } from "./kinds";
import Default, { helper } from "./helper";
import json = require("./data.json");
import "./side-effect";
export * from "./shapes";
export * as kinds from "./kinds";
export { helper as help, Repo };
export type { Row };

export const LIMIT = 8;
let counter = 0;
var legacy: string | undefined;
const { a, b: renamed, ...rest } = helper();
const [first, , third] = [1, 2, 3];

export enum Color {
  Red,
  Green = "green",
}

declare const enum Flags {
  None = 0,
}

export type Id = string | number;
type Mapper<T, U = T> = (value: T) => U;

export interface Shape {
  readonly name: string;
  side?: number;
  area(): number;
  scale(factor: number): Shape;
  new (side: number): Shape;
  [key: string]: unknown;
}

interface Named extends Shape, Rec {
  label: string;
}

export abstract class Base<T extends Shape = Shape> implements Named {
  static count = 0;
  readonly name: string = "base";
  label = "";
  #secret = 1;
  private cache?: Map<Id, T>;
  declare side: number;
  [key: string]: unknown;

  constructor(protected readonly repo: Repo, public kind: Kind) {
    Base.count++;
  }

  abstract area(): number;

  get secret(): number {
    return this.#secret;
  }

  set secret(value: number) {
    this.#secret = value;
  }

  static create<S extends Shape>(this: new () => S): S {
    return new this();
  }

  scale(factor: number): Shape;
  scale(factor: string): Shape;
  scale(factor: number | string): Shape {
    return this;
  }

  handler = (event: Event): void => {
    counter += 1;
  };

  async *rows(): AsyncGenerator<Row> {
    yield* this.repo.all();
  }
}

export default class Square extends Base {
  area(): number {
    return (this.side ?? 0) ** 2;
  }
}

export function total(shapes: Shape[]): number;
export function total(...shapes: Shape[]): number;
export function total(...shapes: any[]): number {
  function add(a: number, b: number): number {
    return a + b;
  }
  const double: Mapper<number> = (v) => v * 2;
  return shapes.flat().reduce((sum, s) => add(sum, double(s.area())), 0);
}

export const load = async function named(id: Id): Promise<Row | undefined> {
  const file = path.join(__dirname, `${id}.json`);
  return JSON.parse(fs.readFileSync(file, "utf8")) as Row;
};

export function* ids(): Generator<Id> {
  yield first;
}

export namespace Geometry {
  export const PI = 3.14;
  export function circle(r: number): number {
    return PI * r * r;
  }
  export namespace Inner {
    export class Point {}
  }
}

declare module "./store" {
  interface Repo {
    extra(): void;
  }
}

declare global {
  interface Window {
    shop: Square;
  }
  function trackEvent(name: string): void;
}

declare function external(input: string): number;

function assertShape(value: unknown): asserts value is Shape {}

@sealed
class Decorated {
  @observable() field = 1;

  @bound
  method(@inject("x") param: string) {}
}

const lazy = () => import("./lazy");
const object = {
  method() {
    return third;
  },
  arrow: () => renamed,
  [`computed`]: a,
};

export var count = 0;
export let store = helper();
export const { skip, ...others } = object;
const [head, ...tail] = [first, third];

class Labelled {
  constructor(readonly label?: string) {}
}
