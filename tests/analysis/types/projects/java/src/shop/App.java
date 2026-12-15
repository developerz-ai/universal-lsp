package shop;

public class App {
  private final Repo repo = new Repo();

  void run(java.util.Map<String, Store> byName) {
    // A field read without `this`: Repo.find, then what find returns
    // (another file's declared result) and its method.
    repo.find("a").get("k");
    // A static factory from another file, then a member of what it returns.
    var made = Repo.create();
    made.cached().put("k");
    // Unknown stays unknown: candidates only.
    var entry = byName.get("a");
    entry.put("k");
  }
}
