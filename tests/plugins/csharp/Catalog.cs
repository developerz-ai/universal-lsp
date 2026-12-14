using System;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace Shop.Catalog;

public delegate void Sold(Item item);

public interface IStore<T>
{
    T? Find(int id);
}

public abstract record Entity(int Id);

[Table("items")]
public record Item(int Id, string Sku) : Entity(Id);

public class Store : IStore<Item>, Shop.Catalog.IAudited
{
    private readonly Item[] _items = Array.Empty<Item>();

    public event EventHandler? Changed;

    public event Sold Sold
    {
        add { }
        remove { }
    }

    public Item? Find(int id) => _items[id];

    public Shop.Catalog.Item Cast(object value)
    {
        if (value is Item item && value is not Entity)
        {
            return item;
        }
        var type = typeof(Entity);
        var other = value as Item;
        return (Item)value;
    }
}

public interface IAudited
{
}

public class Checkout
{
    private readonly Store? _store;

    public void Run(Store? store)
    {
        _store?.Find(1);
        store?.Cast(Build(2));
        var line = new Shop.Catalog.Item(3, "sku");

        Item Build(int id) => new Item(id, "sku");

        try
        {
            foreach (Item item in store.All(i => i.Id))
            {
                Parse("1", out var parsed);
            }
        }
        catch (CatalogException error)
        {
            throw error;
        }
    }
}

public class CatalogException : Exception
{
}

public static class Schema
{
    public static void Configure(ModelBuilder builder, WebApplication app)
    {
        builder.Entity<Item>().ToTable("catalog_items");
        var group = app.MapGroup("/items");
        group.MapGet("/{id}", (int id) => id);
        app.Map("/legacy", () => "gone");
    }
}

[TestClass]
public class CatalogTests
{
    [DataTestMethod]
    public void FindsAnItem(int id)
    {
        new Store().Find(id);
    }
}
