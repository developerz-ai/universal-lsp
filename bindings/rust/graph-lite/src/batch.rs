//! An ordered list of writes recorded off-graph and applied all or nothing.

use std::ffi::c_int;
use std::ptr::{self, NonNull};

use graph_lite_sys as sys;

use crate::error::{check, Result};
use crate::props::{c_text, Kind, Value};
use crate::{Id, Tag};

/// Build on any one thread, then [`crate::Graph::apply`]. Reusable after
/// apply. Added ids must come from `reserve_node_ids` / `reserve_edge_ids` on
/// the graph the batch is applied to.
#[derive(Debug)]
pub struct Batch {
    raw: NonNull<sys::graph_lite_batch>,
}

// SAFETY: a batch touches no graph and has no thread affinity.
unsafe impl Send for Batch {}

impl Drop for Batch {
    fn drop(&mut self) {
        // SAFETY: `raw` came from the library and is released exactly once.
        unsafe { sys::graph_lite_batch_destroy(self.raw.as_ptr()) }
    }
}

impl Batch {
    pub fn new() -> Result<Self> {
        let mut out = ptr::null_mut();
        // SAFETY: `out` is a valid out-pointer.
        check(
            unsafe { sys::graph_lite_batch_create(&mut out) },
            "graph_lite_batch_create",
        )?;
        Ok(Self {
            raw: NonNull::new(out).expect("the library sets the handle on success"),
        })
    }

    pub(crate) fn as_ptr(&self) -> *const sys::graph_lite_batch {
        self.raw.as_ptr()
    }

    /// Number of operations recorded.
    pub fn len(&self) -> u64 {
        // SAFETY: a live handle.
        unsafe { sys::graph_lite_batch_size(self.raw.as_ptr()) }
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    pub fn add_node(&mut self, node: Id, tag: Tag) -> Result<&mut Self> {
        // SAFETY: a live handle.
        let code = unsafe { sys::graph_lite_batch_add_node(self.raw.as_ptr(), node, tag) };
        check(code, "graph_lite_batch_add_node").map(|()| self)
    }

    pub fn add_edge(&mut self, edge: Id, source: Id, target: Id, tag: Tag) -> Result<&mut Self> {
        // SAFETY: a live handle.
        let code =
            unsafe { sys::graph_lite_batch_add_edge(self.raw.as_ptr(), edge, source, target, tag) };
        check(code, "graph_lite_batch_add_edge").map(|()| self)
    }

    pub fn remove_node(&mut self, node: Id) -> Result<&mut Self> {
        // SAFETY: a live handle.
        let code = unsafe { sys::graph_lite_batch_remove_node(self.raw.as_ptr(), node) };
        check(code, "graph_lite_batch_remove_node").map(|()| self)
    }

    pub fn remove_edge(&mut self, edge: Id) -> Result<&mut Self> {
        // SAFETY: a live handle.
        let code = unsafe { sys::graph_lite_batch_remove_edge(self.raw.as_ptr(), edge) };
        check(code, "graph_lite_batch_remove_edge").map(|()| self)
    }

    /// Records a property write.
    pub fn set_property(
        &mut self,
        kind: Kind,
        owner: Id,
        key: &str,
        value: impl Into<Value>,
    ) -> Result<&mut Self> {
        let (batch, kind) = (self.raw.as_ptr(), kind as c_int);
        // SAFETY (each arm): a live handle and NUL-terminated strings.
        let recorded = match value.into() {
            Value::Int(value) => {
                let key = c_text(key, "graph_lite_batch_set_int")?;
                let code = unsafe {
                    sys::graph_lite_batch_set_int(batch, kind, owner, key.as_ptr(), value)
                };
                check(code, "graph_lite_batch_set_int")
            }
            Value::Double(value) => {
                let key = c_text(key, "graph_lite_batch_set_double")?;
                let code = unsafe {
                    sys::graph_lite_batch_set_double(batch, kind, owner, key.as_ptr(), value)
                };
                check(code, "graph_lite_batch_set_double")
            }
            Value::Bool(value) => {
                let key = c_text(key, "graph_lite_batch_set_bool")?;
                let code = unsafe {
                    sys::graph_lite_batch_set_bool(
                        batch,
                        kind,
                        owner,
                        key.as_ptr(),
                        c_int::from(value),
                    )
                };
                check(code, "graph_lite_batch_set_bool")
            }
            Value::String(value) => {
                let key = c_text(key, "graph_lite_batch_set_string")?;
                let value = c_text(&value, "graph_lite_batch_set_string")?;
                let code = unsafe {
                    sys::graph_lite_batch_set_string(
                        batch,
                        kind,
                        owner,
                        key.as_ptr(),
                        value.as_ptr(),
                    )
                };
                check(code, "graph_lite_batch_set_string")
            }
        };
        recorded.map(|()| self)
    }
}
