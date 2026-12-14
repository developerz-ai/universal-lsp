import { Counter, LIMIT } from "./lib/counter";
import * as stores from "./lib/store";

interface Panel<T> {
  item: T;
}

export class Page implements Panel<Counter> {
  item = new Counter();

  open(w: ShopWindow, seen: Map<string, stores.Store>): Array<Counter> | null {
    boot();
    hiddenBoot();
    const limit = LIMIT;
    for (const shopEnv of [limit]) {
      w.shop = String(shopEnv);
    }
    return shopEnv ? [this.item] : null;
  }
}

export { LIMIT as max };
