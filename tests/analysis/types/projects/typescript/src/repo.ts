import { Store } from "./store";

export class Repo {
  private store: Store = new Store();

  find(id: string): Store {
    return this.store;
  }

  save(id: string): void {}
}

export function makeRepo(): Repo {
  return new Repo();
}

export function makeAnything() {
  return Math.random() > 0.5 ? new Repo() : null;
}
