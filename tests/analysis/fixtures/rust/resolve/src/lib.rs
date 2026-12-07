pub mod shapes;
mod util;

use crate::shapes::Circle;

pub fn total() -> f64 {
    let c = Circle::new(1.0);
    c.area() + util::double(2.0)
}
