using System;
using System.Collections.Generic;

namespace Shop.Properties;

public class Item
{
    public static int Limit = 10;

    public int Id { get; set; }

    public string Name { get; init; } = "";

    public string Label => Name + Id;

    public Item? Next { get; set; }

    public string this[int i] => Name;

    public int Twice()
    {
        return Id + this.Id;
    }

    public int Before(Item other)
    {
        return other.Id - Id;
    }
}

public class Reader
{
    public int Read(Item item, Item? maybe, object value)
    {
        var id = item.Id;
        var label = item.Label;
        var next = maybe?.Next;
        var nested = item.Next.Id;
        var limit = Item.Limit;
        var name = nameof(item.Name);
        var first = item[0];
        var fresh = new Item { Id = 1, Name = "a" };
        var unknown = ((dynamic)value).Id;
        Console.WriteLine(item.Name);
        return id + limit + Math.Max(item.Id, 0);
    }

    public int Count(List<Item> items)
    {
        return items.Count;
    }

    public int Id2 => Id;
}

// Holder has a member of each name below, and none of these uses is one of
// them: a reads/writes edge to a Holder member here is a wrong one.
public class Holder
{
    public int Id { get; set; }
    public string Name { get; set; } = "";
    public string Label { get; set; } = "";
    public Item? Next { get; set; }
    public Item? Customer { get; set; }

    public object Shapes(Item item, Item[] items, Order order, Tag tag, int id)
    {
        var known = item is Item { Id: 1, Name: var name };
        var any = item is { Label: "a" };
        var picked = Pick(item: item, Id: id);
        var pair = (Id: 1, Label: "a");
        var anon = new { Id = 2, item.Name };
        var copy = tag with { Id = 3 };
        Item made = new() { Id = 4 };
        var nested = new Order { Customer = { Id = 5 }, Lines = new List<Item> { } };
        var query = from x in items let Next = x.Next join y in items on x.Id equals y.Id into Label select Next;
        Twice:
        goto Twice;
    }

    private static object Pick(Item item, int Id) => item;
}

public class Order
{
    public Item Customer { get; set; } = new Item();
    public List<Item> Lines { get; set; } = new List<Item>();
}

public record Tag(int Id);
