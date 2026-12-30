// What each construct of TypeScript is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
export const LIMIT = 8 as const; // defs: constant LIMIT
let counter = 0; // defs: variable counter
const { a, b: renamed } = helper(); // defs: constant a | constant renamed

type Id = string | number; // defs: type Id
type Mapper<T> = (value: T) => T; // defs: type Mapper

export enum Color { // defs: enum Color
  Red, // defs: enum_member Color.Red
  Green = "green", // defs: enum_member Color.Green
}
const enum Flags { // defs: enum Flags
  None = 0, // defs: enum_member Flags.None
}

export interface Shape { // defs: interface Shape
  readonly name: string; // defs: field Shape.name
  area(): number; // defs: method Shape.area
}

abstract class Base implements Shape { // defs: class Base
  static readonly MAX = 8; // defs: constant Base.MAX
  static count = 0; // defs: field Base.count
  readonly name: string = "base"; // defs: field Base.name

  constructor(protected readonly id: Id) {} // defs: method Base.constructor | field Base.id

  abstract area(): number; // defs: method Base.area

  handler = (event: Event): void => {}; // defs: field Base.handler
}

const Square = class extends Base { // defs: class Square
  area(): number { // defs: method Square.area
    return counter + a + renamed;
  }
};

export function total(shapes: Shape[]): number; // defs: function total
export function total(shapes: Shape[]): number { // defs: function total
  const add = (x: number, y: Shape) => x + y.area(); // defs: function total.add
  return shapes.reduce(add, 0);
}

export const load = async (id: Id): Promise<void> => {}; // defs: function load

namespace Geometry { // defs: module Geometry
  export const PI = 3.14; // defs: constant Geometry.PI
  export let scale = 1; // defs: variable Geometry.scale
  export const half = PI > 3 ? (r: number) => r / 2 : Number; // defs: constant Geometry.half
  let unit: string; // defs: variable Geometry.unit
  export function circle(r: number): number { // defs: function Geometry.circle
    return PI * r * r * scale;
  }
  export class Point {} // defs: class Geometry.Point
}

declare global {
  interface Window { // defs: interface Window
    shop: Shape; // defs: field Window.shop
  }
  const VERSION: string; // defs: constant VERSION
  var legacy: string; // defs: variable legacy
}

declare const BUILD: string; // defs: constant BUILD
declare let mode: string; // defs: variable mode
export declare const RELEASE: string; // defs: constant RELEASE

declare module "db" { // defs: module db
  export const row: Shape; // defs: constant db.row
  let open: boolean; // defs: variable db.open
}

const object = { // defs: constant object
  method() {}, // defs: method object.method
  arrow: () => {}, // defs: method object.arrow
};
