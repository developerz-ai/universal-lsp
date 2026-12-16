using System.Collections.Generic;
using System.Threading.Tasks;

namespace Shop;

public record Price(Store From, decimal Amount);

public class Store
{
    public string Get(string key) => key;

    public Store Where(string key) => this;
}

public class Repo
{
    private Store _store = new(), _spare;

    public Store Primary { get; set; }

    public static int Count;

    public static Repo Create() => new Repo();

    public Store Find(string id)
    {
        Count += 1;
        return this._spare ?? _store;
    }

    public async Task<Store> LoadAsync(string id) => _store;
}

public class App
{
    public async Task Run(Store[] all, List<Store> list, object any)
    {
        var repo = Repo.Create();
        Store found = repo.Find("a"), other = null;
        var again = found.Where("a")?.Where("b");
        var loaded = await repo.LoadAsync("a");
        var first = all[0];
        var count = Repo.Count;
        var price = new Price(found, 1.5m);
        var from = price.From;
        foreach (Store each in list) each.Get("k");
        if (any is Store store) store.Get("k");
        list.ForEach(item => item.Get("k"));
    }
}
