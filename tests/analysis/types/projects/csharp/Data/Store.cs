namespace Shop.Data;

public class Store
{
    public static Store Open(string path) => new Store();

    public string Get(string key) => key;

    public void Put(string key) { }

    public Store Where(string key)
    {
        return this;
    }
}
