pub struct Circle {
    r: f64,
}

impl Circle {
    pub fn new(r: f64) -> Self {
        Circle { r }
    }

    pub fn area(&self) -> f64 {
        self.r * self.scale()
    }

    fn scale(&self) -> f64 {
        1.0
    }
}
