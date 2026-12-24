const MILE: f64 = 1609.0;

pub enum Unit {
    Metre,
    Mile,
    Custom { factor: f64 },
}

pub fn to_metres(n: f64, unit: Unit) -> f64 {
    match unit {
        Unit::Metre => n,
        Unit::Mile => n * MILE,
        Unit::Custom { factor } => n * factor,
    }
}

fn hidden() -> f64 {
    MILE
}
