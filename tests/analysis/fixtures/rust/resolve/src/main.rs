use my_app::shapes::Circle;
use units::{Unit, LIMIT};

fn main() {
    let limit = LIMIT;
    let area = [1.0, 2.0].map(Circle::new).map(|c| c.area());
    assert!(area[0] < LIMIT, "{}", limit);
    my_app::total();
    units::to_metres(1.0, Unit::Custom { factor: limit });
    units::miles!(2.0);
    units::hidden();
}
