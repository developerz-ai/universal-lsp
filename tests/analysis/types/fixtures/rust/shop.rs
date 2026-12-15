struct Store {
    name: String,
    hits: u32,
}

impl Store {
    fn new(name: &str) -> Self {
        Store { name: name.to_string(), hits: 0 }
    }
    fn get(&self, key: &str) -> &String {
        &self.name
    }
}

struct Repo {
    store: Store,
}

impl Repo {
    fn find(&self, key: &str) -> &Store {
        &self.store
    }
}

fn run(maybe: Option<Store>) {
    let repo = Repo { store: Store::new("a") };
    let found = repo.find("k");
    let value = found.get("k");
    let count = found.hits;
    let inner = maybe.unwrap();
    let number = 1;
}
