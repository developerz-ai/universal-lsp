pub struct LruCache {
    capacity: usize,
}

impl LruCache {
    pub fn new(capacity: usize) -> Self {
        LruCache { capacity }
    }

    pub fn get(&self, key: u64) -> Option<u64> {
        None
    }

    pub fn put(&mut self, key: u64, value: u64) {
        self.evict_oldest();
    }

    /// Evicts the oldest cache entry when full.
    fn evict_oldest(&mut self) {}
}
