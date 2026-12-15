class Store {
  private final String name = "a";
  int hits;

  String get(String key) { return name; }
}

class Repo {
  private final Store store = new Store();

  static Repo create() { return new Repo(); }

  Store find(String key) { return store; }
}

class Shop {
  void run(java.util.Map<String, Store> byName) {
    Repo repo = Repo.create();
    var found = repo.find("k");
    var value = found.get("k");
    var count = found.hits;
    var entry = byName.get("a");
  }
}
