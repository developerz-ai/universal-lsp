//! Everyday Rust: every form a definition, an import or a use takes.
extern crate alloc;

use std::collections::{self, HashMap as Map};
use std::fmt::*;
use crate::store::{Repo, kinds::{Kind, Level as Lvl}};
pub use self::shapes::Shape;
use crate::geo::{circles::{self, Circle}};

pub const LIMIT: usize = 8;
static mut COUNTER: u32 = 0;
pub type Id = u64;

macro_rules! square {
    ($x:expr) => {
        $x * $x
    };
}

#[derive(Debug, Clone)]
pub enum Event {
    Started,
    Moved { x: i32, y: i32 },
    Named(String),
}

pub union Bits {
    int: u32,
    float: f32,
}

pub struct Pair<T>(pub T, T);

pub struct Unit;

pub trait Area {
    const SIDES: u32;
    type Output;

    fn area(&self) -> f64;

    fn describe(&self) -> String {
        format!("{}", self.area())
    }
}

pub mod shapes {
    pub struct Shape {
        pub side: f64,
    }

    pub(crate) mod inner {
        pub fn helper() -> u32 {
            1
        }
    }
}

impl Area for shapes::Shape {
    const SIDES: u32 = 4;
    type Output = f64;

    fn area(&self) -> f64 {
        square!(self.side)
    }
}

impl<T: Clone> Pair<T> {
    pub const ZERO: usize = 0;

    pub fn first(&self) -> T {
        self.0.clone()
    }

    fn swap(self) -> Pair<T> {
        Pair(self.1, self.0)
    }
}

impl<T> Default for Pair<T>
where
    T: Default,
{
    fn default() -> Self {
        Pair(T::default(), T::default())
    }
}

pub fn total<S: Area + ?Sized>(items: &[Box<S>]) -> f64 {
    fn add(a: f64, b: f64) -> f64 {
        a + b
    }
    let double = |v: f64| v * 2.0;
    let mut sum = 0.0;
    for item in items {
        sum = add(sum, double(item.area()));
    }
    sum
}

pub async fn load(repo: &dyn Repo, id: Id) -> Option<Event> {
    let kind = Kind::from(id);
    match repo.find(id).await {
        Some(name) => Some(Event::Named(name)),
        None if kind == Kind::Empty => Some(Event::Started),
        None => None,
    }
}

extern "C" {
    fn abs(input: i32) -> i32;
    static errno: i32;
}

pub unsafe extern "C" fn exported(value: i32) -> i32 {
    abs(value)
}

pub fn pick(n: u32) -> u32 {
    match n {
        élément => élément,
    }
}

macro_rules! cfg_net {
    ($($item:item)*) => {
        $( #[cfg(feature = "net")] $item )*
    };
}

cfg_net! {
    /// Opens a socket.
    pub fn connect(addr: &str) -> Socket {
        Socket { fd: addr.len() }
    }

    pub struct Socket {
        fd: usize,
    }
}
