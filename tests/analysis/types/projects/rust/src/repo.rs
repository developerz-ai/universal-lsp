use crate::store::{Cache, Store};

pub struct Repo {
    pub store: Store,
    pub cache: Cache,
}

impl Repo {
    pub fn find(&self, key: &str) -> &Store {
        &self.store
    }
    pub fn cached(&self) -> &Cache {
        &self.cache
    }
}

pub fn make_repo() -> Repo {
    Repo { store: Store::new(), cache: Cache {} }
}
