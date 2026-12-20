import { Component, useState } from "react";

interface Item {
  id: number;
  label: string;
}

interface PanelProps {
  items: Item[];
  title?: string;
  onPick: (item: Item) => void;
}

class Picker {
  private last: Item | null = null;

  pick(item: Item): Picker {
    this.last = item;
    return this;
  }

  count(): number {
    return 1;
  }
}

export class Panel extends Component<PanelProps> {
  private picker = new Picker();

  choose(item: Item) {
    const picked = this.picker.pick(item);
    return picked.count();
  }

  render() {
    const { items, title = "Items" } = this.props;
    return (
      <section className="panel">
        <h2>{title}</h2>
        {items.map((item) => (
          <Row key={item.id} item={item} onClick={() => this.choose(item)} />
        ))}
      </section>
    );
  }
}

function Row({ item, onClick }: { item: Item; onClick: () => void }) {
  const [open, setOpen] = useState(false);
  const label = item.label;
  return (
    <>
      <button onClick={onClick}>{label}</button>
      {open && <span onMouseLeave={() => setOpen(false)}>{item.id}</span>}
    </>
  );
}

const only: Item = { id: 1, label: "one" };
export const one = <Row item={only} onClick={() => new Picker().pick(only)} />;
