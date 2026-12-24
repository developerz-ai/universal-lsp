// What each construct of Rust is (docs/plugins/kinds.md). After `defs:`, the
// definitions named on that line; a line without it has none (kinds_test.cpp).
pub const LIMIT: usize = 8; // defs: constant LIMIT
static NAME: &str = "shop"; // defs: constant NAME
static mut COUNTER: u32 = 0; // defs: variable COUNTER

pub type Id = u64; // defs: type Id

macro_rules! square { // defs: macro square
    ($x:expr) => { $x * $x };
}

pub enum Event { // defs: enum Event
    Started, // defs: enum_member Event::Started
    Moved { x: i32 }, // defs: enum_member Event::Moved | field Event::Moved::x
    Named(String), // defs: enum_member Event::Named
}

pub struct Pair { // defs: struct Pair
    pub left: Id, // defs: field Pair::left
}
pub struct Unit; // defs: struct Unit
pub union Bits { // defs: struct Bits
    int: u32, // defs: field Bits::int
}

pub trait Area { // defs: interface Area
    const SIDES: u32; // defs: constant Area::SIDES
    type Output; // defs: type Area::Output
    fn area(&self) -> f64; // defs: method Area::area
    fn twice(&self) -> f64 { // defs: method Area::twice
        self.area() * 2.0
    }
}

impl Area for Pair {
    const SIDES: u32 = 2; // defs: constant Pair::SIDES
    type Output = f64; // defs: type Pair::Output
    fn area(&self) -> f64 { // defs: method Pair::area
        square!(self.left) as f64
    }
}

impl Pair {
    pub fn new(left: Id) -> Self { // defs: method Pair::new
        fn check(left: Id) -> Id { left } // defs: function Pair::new::check
        Pair { left: check(left) }
    }
}

pub mod shapes { // defs: module shapes
    pub struct Shape; // defs: struct shapes::Shape
    pub fn helper() -> usize { // defs: function shapes::helper
        super::LIMIT
    }
}

extern "C" {
    fn abs(input: i32) -> i32; // defs: function abs
}
