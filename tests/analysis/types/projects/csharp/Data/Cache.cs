namespace Shop.Data;

/// Every method of it is one of `Store`'s too: the names alone decide nothing.
public class Cache
{
    public static Cache Open(string path) => new Cache();

    public string Get(string key) => key;

    public void Put(string key) { }

    public Cache Where(string key) => this;
}
