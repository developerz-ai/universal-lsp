using System.Threading.Tasks;

namespace Shop.Data;

public class Repo : RepoBase
{
    private readonly Store _store;
    private Cache _cache = new(), _spare;

    public Cache Cache => _cache;
    public Store Primary { get; set; } = new();

    public Repo(Store store)
    {
        _store = store;
    }

    public Cache Spare() => _spare;

    public static Repo Create() => new Repo(new Store());

    public Store Find(string id)
    {
        _cache.Put(id);
        this._spare.Put(id);
        Primary.Put(id);
        return _store;
    }

    public async Task<Store> FindAsync(string id)
    {
        var found = await LoadAsync(id);
        found.Put(id);
        return found;
    }

    private async Task<Store> LoadAsync(string id) => _store;

    // Overloads: which one a call picks is not read.
    public Store Pick(int id) => _store;

    public Cache Pick(string id) => _cache;
}
