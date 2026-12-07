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
