import React, { useState } from "react";
import { Button } from "./button";

interface Props {
  label: string;
}

/** A counter. */
export function Counter({ label }: Props) {
  const [count, setCount] = useState(0);
  return <Button onClick={() => setCount(count + 1)}>{label}: {count}</Button>;
}

export const Wrapper = (props: Props) => <Counter label={props.label} />;

it("renders", () => {
  render(<Counter label="x" />);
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
