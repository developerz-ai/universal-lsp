using System.Collections.Generic;
using Shop.Data;

namespace Shop.Services;

public interface IReport
{
    Store Run(string id);
}

public class Report : IReport
{
    private readonly Repo _repo = Repo.Create();
    private object _any;

    public Store Run(string id)
    {
        // Members of types from other files, declared and inferred.
        _repo.Find(id).Get("k");
        _repo.Find(id).Where("a").Where("b").Put("k");
        _repo.Cache.Get("k");
        _repo.Primary.Get("k");
        var repo = Repo.Create();
        repo.Find(id)?.Get("k");
        // A base's field, from a third file.
        repo.Spare().Put("k");
        repo.Shared.Put("k");
        Store first = repo.Find(id), second = null;
        second.Put("k");
        var chosen = id == null ? first : repo.Find(id);
        chosen.Get("k");
        var opened = Cache.Open("path");
        opened.Put("k");
        return first;
    }

    public void Shapes(object value, List<Store> list, Store[] all)
    {
        foreach (Store each in list) each.Put("k");
        foreach (var item in all)
        {
            item.Put("k"); // `var` in a loop is not read
        }
        if (value is Cache cache && cache.Get("k") != null)
        {
            cache.Put("k");
        }
        switch (value)
        {
            case Store store:
                store.Put("k");
                break;
            case Cache store:
                store.Put("k");
                break;
        }
        ((Store)value).Get("k");
        all[0].Put("k");
        var (left, right) = Both();
        left.Put("k");
    }

    public void Unproven(dynamic given, List<Cache> list)
    {
        given.Get("k");
        _any.Put("k");
        list.First().Put("k");
        Repo.Create().Pick("a").Put("k");
        new Stats().Misses().Put("k");
        list.ForEach(_repo => _repo.Put("k"));
        var names = from _repo in list where _repo.Get("k") != null select _repo;
    }

    private (Store, Cache) Both() => (null, null);
}
