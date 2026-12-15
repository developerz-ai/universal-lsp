//! The graph handle: nodes, edges, store queries, snapshots and files.

use std::ffi::CString;
use std::ops::Deref;
use std::path::Path;
use std::ptr::{self, NonNull};

use graph_lite_sys as sys;

use crate::batch::Batch;
use crate::error::{check, fill_ids, Error, Result};
use crate::{Id, Tag};

/// A property graph. Reads take `&self`, writes `&mut self`.
#[derive(Debug)]
pub struct Graph {
    raw: NonNull<sys::graph_lite_graph>,
}

// SAFETY: a graph has no thread affinity; the library asks only that one thread
// at a time uses a writable handle, which `&mut self` on every write and the
// absence of `Sync` guarantee.
unsafe impl Send for Graph {}

impl Drop for Graph {
    fn drop(&mut self) {
        // SAFETY: `raw` came from the library and is released exactly once.
        unsafe { sys::graph_lite_graph_destroy(self.raw.as_ptr()) }
    }
}

/// An edge's endpoints and tag.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct EdgeInfo {
    pub source: Id,
    pub target: Id,
    pub tag: Tag,
}

/// A read-only graph frozen at [`Graph::snapshot`]. It derefs to [`Graph`] for
/// every read, may outlive its source, and is safe to share between threads.
#[derive(Debug)]
pub struct Snapshot(Graph);

// SAFETY: the library serves a read-only handle to any number of threads, and
// `Deref` (never `DerefMut`) exposes only the `&self` reads.
unsafe impl Sync for Snapshot {}

impl Deref for Snapshot {
    type Target = Graph;

    fn deref(&self) -> &Graph {
        &self.0
    }
}

/// A path as the C ABI takes it: NUL-terminated, UTF-8.
fn c_path(path: &Path, operation: &'static str) -> Result<CString> {
    let text = path
        .to_str()
        .ok_or(Error::refused(operation, "the path is not valid UTF-8"))?;
    CString::new(text).map_err(|_| Error::refused(operation, "the path contains a NUL byte"))
}

impl Graph {
    pub fn new() -> Result<Self> {
        let mut out = ptr::null_mut();
        // SAFETY: `out` is a valid out-pointer.
        check(
            unsafe { sys::graph_lite_graph_create(&mut out) },
            "graph_lite_graph_create",
        )?;
        Ok(Self::adopt(out))
    }

    fn adopt(raw: *mut sys::graph_lite_graph) -> Self {
        Self {
            raw: NonNull::new(raw).expect("the library sets the handle on success"),
        }
    }

    pub(crate) fn as_ptr(&self) -> *mut sys::graph_lite_graph {
        self.raw.as_ptr()
    }

    /// Opens a saved file as a new graph. A failure carries the byte `offset`.
    pub fn load(path: impl AsRef<Path>) -> Result<Self> {
        let path = c_path(path.as_ref(), "graph_lite_load")?;
        let (mut out, mut offset) = (ptr::null_mut(), 0u64);
        // SAFETY: a NUL-terminated path and two valid out-pointers.
        let code = unsafe { sys::graph_lite_load(path.as_ptr(), &mut out, &mut offset) };
        check(code, "graph_lite_load").map_err(|e| Error {
            offset: Some(offset),
            ..e
        })?;
        Ok(Self::adopt(out))
    }

    /// Writes the graph to `path` atomically; returns the file size in bytes.
    pub fn save(&self, path: impl AsRef<Path>) -> Result<u64> {
        let path = c_path(path.as_ref(), "graph_lite_save")?;
        let mut offset = 0u64;
        // SAFETY: a live handle, a NUL-terminated path, a valid out-pointer.
        let code = unsafe { sys::graph_lite_save(self.as_ptr(), path.as_ptr(), &mut offset) };
        check(code, "graph_lite_save").map_err(|e| Error {
            offset: Some(offset),
            ..e
        })?;
        Ok(offset)
    }

    pub fn add_node(&mut self, tag: Tag) -> Result<Id> {
        let mut id = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_add_node(self.as_ptr(), tag, &mut id) };
        check(code, "graph_lite_add_node").map(|()| id)
    }

    /// Removes a node, its incident edges and their properties.
    pub fn remove_node(&mut self, node: Id) -> Result<()> {
        // SAFETY: a live handle.
        check(
            unsafe { sys::graph_lite_remove_node(self.as_ptr(), node) },
            "graph_lite_remove_node",
        )
    }

    pub fn node_tag(&self, node: Id) -> Result<Tag> {
        let mut tag = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_node_tag(self.as_ptr(), node, &mut tag) };
        check(code, "graph_lite_node_tag").map(|()| tag)
    }

    pub fn add_edge(&mut self, source: Id, target: Id, tag: Tag) -> Result<Id> {
        let mut id = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_add_edge(self.as_ptr(), source, target, tag, &mut id) };
        check(code, "graph_lite_add_edge").map(|()| id)
    }

    pub fn remove_edge(&mut self, edge: Id) -> Result<()> {
        // SAFETY: a live handle.
        check(
            unsafe { sys::graph_lite_remove_edge(self.as_ptr(), edge) },
            "graph_lite_remove_edge",
        )
    }

    pub fn edge_info(&self, edge: Id) -> Result<EdgeInfo> {
        let mut info = EdgeInfo {
            source: 0,
            target: 0,
            tag: 0,
        };
        // SAFETY: a live handle and three valid out-pointers.
        let code = unsafe {
            sys::graph_lite_edge_info(
                self.as_ptr(),
                edge,
                &mut info.source,
                &mut info.target,
                &mut info.tag,
            )
        };
        check(code, "graph_lite_edge_info").map(|()| info)
    }

    pub fn node_count(&self) -> usize {
        // SAFETY: a live handle.
        unsafe { sys::graph_lite_node_count(self.as_ptr()) }
    }

    pub fn edge_count(&self) -> usize {
        // SAFETY: a live handle.
        unsafe { sys::graph_lite_edge_count(self.as_ptr()) }
    }

    /// Ids of the edges leaving `node`, ascending.
    pub fn out_edges(&self, node: Id) -> Result<Vec<Id>> {
        fill_ids("graph_lite_out_edges", 0, |buffer, capacity, count| {
            let mut needed = 0usize;
            // SAFETY: a live handle; `buffer` holds `capacity` ids or is NULL with 0.
            let code = unsafe {
                sys::graph_lite_out_edges(
                    self.as_ptr(),
                    node,
                    buffer,
                    capacity as usize,
                    &mut needed,
                )
            };
            // SAFETY: `count` is the helper's valid out-pointer.
            unsafe { *count = needed as u64 };
            code
        })
    }

    /// Ids of the edges entering `node`, ascending.
    pub fn in_edges(&self, node: Id) -> Result<Vec<Id>> {
        fill_ids("graph_lite_in_edges", 0, |buffer, capacity, count| {
            let mut needed = 0usize;
            // SAFETY: a live handle; `buffer` holds `capacity` ids or is NULL with 0.
            let code = unsafe {
                sys::graph_lite_in_edges(
                    self.as_ptr(),
                    node,
                    buffer,
                    capacity as usize,
                    &mut needed,
                )
            };
            // SAFETY: `count` is the helper's valid out-pointer.
            unsafe { *count = needed as u64 };
            code
        })
    }

    pub fn out_degree(&self, node: Id) -> Result<u64> {
        let mut degree = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_node_out_degree(self.as_ptr(), node, &mut degree) };
        check(code, "graph_lite_node_out_degree").map(|()| degree)
    }

    pub fn in_degree(&self, node: Id) -> Result<u64> {
        let mut degree = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_node_in_degree(self.as_ptr(), node, &mut degree) };
        check(code, "graph_lite_node_in_degree").map(|()| degree)
    }

    /// Neighbor node ids along outgoing edges, in unspecified order.
    pub fn out_neighbors(&self, node: Id) -> Result<Vec<Id>> {
        fill_ids(
            "graph_lite_node_out_neighbors",
            0,
            |buffer, capacity, count| {
                // SAFETY: a live handle; `buffer` holds `capacity` ids or is NULL with 0.
                unsafe {
                    sys::graph_lite_node_out_neighbors(self.as_ptr(), node, buffer, capacity, count)
                }
            },
        )
    }

    /// Neighbor node ids along incoming edges, in unspecified order.
    pub fn in_neighbors(&self, node: Id) -> Result<Vec<Id>> {
        fill_ids(
            "graph_lite_node_in_neighbors",
            0,
            |buffer, capacity, count| {
                // SAFETY: a live handle; `buffer` holds `capacity` ids or is NULL with 0.
                unsafe {
                    sys::graph_lite_node_in_neighbors(self.as_ptr(), node, buffer, capacity, count)
                }
            },
        )
    }

    /// Footprint estimate in bytes.
    pub fn memory_usage(&self) -> Result<u64> {
        let mut bytes = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_graph_memory_usage(self.as_ptr(), &mut bytes) };
        check(code, "graph_lite_graph_memory_usage").map(|()| bytes)
    }

    /// A read-only view frozen now. It may outlive this graph.
    pub fn snapshot(&self) -> Result<Snapshot> {
        let mut out = ptr::null_mut();
        // SAFETY: a live handle and a valid out-pointer.
        check(
            unsafe { sys::graph_lite_snapshot(self.as_ptr(), &mut out) },
            "graph_lite_snapshot",
        )?;
        Ok(Snapshot(Self::adopt(out)))
    }

    /// Reserves `count` consecutive node ids for a batch.
    pub fn reserve_node_ids(&mut self, count: u64) -> Result<std::ops::Range<Id>> {
        let mut first = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_reserve_node_ids(self.as_ptr(), count, &mut first) };
        check(code, "graph_lite_reserve_node_ids").map(|()| first..first + count)
    }

    /// Reserves `count` consecutive edge ids for a batch.
    pub fn reserve_edge_ids(&mut self, count: u64) -> Result<std::ops::Range<Id>> {
        let mut first = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_reserve_edge_ids(self.as_ptr(), count, &mut first) };
        check(code, "graph_lite_reserve_edge_ids").map(|()| first..first + count)
    }

    /// Applies a batch, all or nothing. A refusal carries `batch_index`.
    pub fn apply(&mut self, batch: &Batch) -> Result<()> {
        let mut index = u64::MAX;
        // SAFETY: two live handles and a valid out-pointer.
        let code =
            unsafe { sys::graph_lite_batch_apply(self.as_ptr(), batch.as_ptr(), &mut index) };
        check(code, "graph_lite_batch_apply").map_err(|e| Error {
            batch_index: (index != u64::MAX).then_some(index),
            ..e
        })
    }

    pub fn compaction_debt(&self) -> Result<f64> {
        let mut ratio = 0.0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_compaction_debt(self.as_ptr(), &mut ratio) };
        check(code, "graph_lite_compaction_debt").map(|()| ratio)
    }

    /// Builds a compacted base on the calling thread; the next write installs it.
    pub fn compact(&mut self) -> Result<()> {
        // SAFETY: a live handle.
        check(
            unsafe { sys::graph_lite_compact(self.as_ptr()) },
            "graph_lite_compact",
        )
    }
}
