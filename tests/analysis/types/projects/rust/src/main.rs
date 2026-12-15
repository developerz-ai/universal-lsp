mod repo;
mod store;

use repo::{make_repo, Repo};
use store::Store;

fn run(repo: &Repo, maybe: Option<Store>) {
    // A declared parameter: Repo::find, then what find returns (another
    // file's declared result) and its method.
    repo.find("a").get("k");
    // A factory from another file, then a method of what it returns.
    let made = make_repo();
    made.cached().put("k");
    // A field of a type from another file.
    made.store.put("k");
    // Unknown stays unknown: candidates only.
    let inner = maybe.unwrap();
    inner.get("k");
}

fn main() {
    run(&make_repo(), None);
}
