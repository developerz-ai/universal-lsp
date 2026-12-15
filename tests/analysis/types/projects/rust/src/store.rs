pub struct Store {}

impl Store {
    pub fn new() -> Self {
        Store {}
    }
    pub fn get(&self, key: &str) -> bool {
        true
    }
    pub fn put(&self, key: &str) {}
}

pub struct Cache {}

impl Cache {
    pub fn get(&self, key: &str) -> bool {
        true
    }
    pub fn put(&self, key: &str) {}
}
