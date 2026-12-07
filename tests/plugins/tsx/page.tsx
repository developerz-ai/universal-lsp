import { useState } from "react";
import { Button } from "./button";

type Props = { title: string };

export function UserCard({ title }: Props) {
  const [open, setOpen] = useState(false);
  return <Button onClick={() => setOpen(!open)}>{title}</Button>;
}

export default function Page() {
  const api = process.env.NEXT_PUBLIC_API_URL;
  return <UserCard title={api ?? "none"} />;
}

describe("UserCard", () => {
  it("renders", () => UserCard({ title: "x" }));
});
