package shop;

public class Repo {
  private final Store store = new Store();
  private final Cache cache = new Cache();

  public static Repo create() { return new Repo(); }

  public Store find(String key) { return store; }
  public Cache cached() { return cache; }
}
