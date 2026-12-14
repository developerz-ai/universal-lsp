import { Store } from "./store";

export const LIMIT = 10;
const shared = new Store();
const handlers = { reset: () => shared.put("n") };

export class Counter {
  #count = 0;

  add(): number {
    const LIMIT = 1; // a local: not the module's
    this.#bump();
    handlers.reset();
    return LIMIT;
  }

  #bump(): void {
    this.#count += 1;
  }
}
