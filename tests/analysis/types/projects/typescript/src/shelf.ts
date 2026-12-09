import { Cache, Store } from "./store";

export class Shelf {
  cache: Cache = new Cache();

  top(): Store {
    return new Store();
  }
}
