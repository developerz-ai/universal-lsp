mod convert;

pub use convert::{to_metres, Unit};

pub const LIMIT: f64 = 1000.0;

#[macro_export]
macro_rules! miles {
    ($n:expr) => {
        $crate::to_metres($n, $crate::Unit::Mile)
    };
}
