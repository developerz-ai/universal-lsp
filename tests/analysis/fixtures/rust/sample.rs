use std::collections::HashMap;
use std::io::{self, Read};
use crate::shapes::Shape as BaseShape;

pub const PI: f64 = 3.14;

/// A circle.
#[derive(Debug)]
pub struct Circle {
    pub radius: f64,
}

pub trait Area {
    fn area(&self) -> f64;
}

impl Circle {
    pub fn new(radius: f64) -> Self {
        Circle { radius }
    }
}

impl Area for Circle {
    fn area(&self) -> f64 {
        PI * self.radius * self.radius
    }
}

pub(crate) async fn load(map: &HashMap<String, Circle>) -> io::Result<f64> {
    let total = map.values().map(|c| c.area()).sum();
    println!("{}", total);
    Ok(total)
}

mod tests {
    use super::*;

    #[test]
    fn area_is_positive() {
        assert!(Circle::new(1.0).area() > 0.0);
    }
}
