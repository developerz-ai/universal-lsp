//! graph-lite for Rust: a safe, complete wrapper over the C ABI.
//!
//! Handles release themselves on drop. Writes take `&mut self`, so the
//! library's one-writer rule is the borrow checker's; a [`Snapshot`] is the
//! `Sync` read-only view to share between threads.
//!
//! ```no_run
//! use graph_lite::{Graph, Kind};
//!
//! let mut graph = Graph::new()?;
//! let a = graph.add_node(1)?;
//! let b = graph.add_node(1)?;
//! graph.add_edge(a, b, 7)?;
//! graph.set_property(Kind::Node, a, "name", "first")?;
//! assert_eq!(graph.traverse(a, &Default::default())?.collect::<Vec<_>>(), [a, b]);
//! # Ok::<(), graph_lite::Error>(())
//! ```

mod algo;
mod batch;
mod error;
mod graph;
mod props;
mod walk;

use std::ffi::CStr;

use graph_lite_sys as sys;

pub use algo::{Pagerank, Partition};
pub use batch::Batch;
pub use error::{status_string, Error, Result, Status};
pub use graph::{EdgeInfo, Graph, Snapshot};
pub use props::{Kind, Value, ValueKind};
pub use walk::{Cursor, CursorKind, Direction, Filter, Order, Tags, Traversal, Walk};

/// A node id or an edge id. 0 is never valid; ids are never reused.
pub type Id = u64;
/// A caller-defined type tag.
pub type Tag = u64;

/// `(major, minor, patch)` of the linked library.
pub fn version() -> (i32, i32, i32) {
    let (mut major, mut minor, mut patch) = (0, 0, 0);
    // SAFETY: three valid out-pointers.
    unsafe { sys::graph_lite_version(&mut major, &mut minor, &mut patch) };
    (major, minor, patch)
}

pub fn version_string() -> String {
    // SAFETY: the library returns a static, NUL-terminated string.
    unsafe { CStr::from_ptr(sys::graph_lite_version_string()) }
        .to_string_lossy()
        .into_owned()
}

/// Fails with `VersionMismatch` unless the linked library is exactly this version.
pub fn check_version(major: i32, minor: i32, patch: i32) -> Result<()> {
    // SAFETY: takes integers only.
    let code = unsafe { sys::graph_lite_check_version(major, minor, patch) };
    error::check(code, "graph_lite_check_version")
}

/// The on-disk format version the linked library writes and accepts.
pub fn format_version() -> u16 {
    // SAFETY: takes no arguments.
    unsafe { sys::graph_lite_format_version() }
}
