#[derive(Clone, Default, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct Row;

impl Row {
    pub fn grade(&self) -> u32 {
        1
    }
}

pub struct Other;

impl Other {
    pub fn grade(&self) -> u32 {
        2
    }
}

#[derive(Clone, Copy)]
pub struct Small;

impl Small {
    pub fn grade(&self) -> u32 {
        3
    }
}

pub fn row() -> Row {
    Row
}
