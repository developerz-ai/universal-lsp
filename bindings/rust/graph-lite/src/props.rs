//! Typed key/value properties on nodes and edges.

use std::ffi::{c_int, CString};

use graph_lite_sys as sys;

use crate::error::{check, Error, Result};
use crate::graph::Graph;
use crate::Id;

/// Which id space a property owner belongs to.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Node = 0,
    Edge = 1,
}

/// The type of value a property currently holds.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ValueKind {
    Int = 0,
    Double = 1,
    Bool = 2,
    String = 3,
}

/// A property value.
#[derive(Debug, Clone, PartialEq)]
pub enum Value {
    Int(i64),
    Double(f64),
    Bool(bool),
    String(String),
}

impl From<i64> for Value {
    fn from(value: i64) -> Self {
        Self::Int(value)
    }
}

impl From<f64> for Value {
    fn from(value: f64) -> Self {
        Self::Double(value)
    }
}

impl From<bool> for Value {
    fn from(value: bool) -> Self {
        Self::Bool(value)
    }
}

impl From<&str> for Value {
    fn from(value: &str) -> Self {
        Self::String(value.to_owned())
    }
}

impl From<String> for Value {
    fn from(value: String) -> Self {
        Self::String(value)
    }
}

/// A key or string value as the C ABI takes it.
pub(crate) fn c_text(text: &str, operation: &'static str) -> Result<CString> {
    CString::new(text)
        .map_err(|_| Error::refused(operation, "a key or string value contains a NUL byte"))
}

impl Graph {
    /// Stores `value` under `key`, replacing any value and value kind it had.
    pub fn set_property(
        &mut self,
        kind: Kind,
        owner: Id,
        key: &str,
        value: impl Into<Value>,
    ) -> Result<()> {
        let (graph, kind) = (self.as_ptr(), kind as c_int);
        // SAFETY (each arm): a live handle and NUL-terminated strings.
        match value.into() {
            Value::Int(value) => {
                let key = c_text(key, "graph_lite_set_int")?;
                let code =
                    unsafe { sys::graph_lite_set_int(graph, kind, owner, key.as_ptr(), value) };
                check(code, "graph_lite_set_int")
            }
            Value::Double(value) => {
                let key = c_text(key, "graph_lite_set_double")?;
                let code =
                    unsafe { sys::graph_lite_set_double(graph, kind, owner, key.as_ptr(), value) };
                check(code, "graph_lite_set_double")
            }
            Value::Bool(value) => {
                let key = c_text(key, "graph_lite_set_bool")?;
                let code = unsafe {
                    sys::graph_lite_set_bool(graph, kind, owner, key.as_ptr(), c_int::from(value))
                };
                check(code, "graph_lite_set_bool")
            }
            Value::String(value) => {
                let key = c_text(key, "graph_lite_set_string")?;
                let value = c_text(&value, "graph_lite_set_string")?;
                let code = unsafe {
                    sys::graph_lite_set_string(graph, kind, owner, key.as_ptr(), value.as_ptr())
                };
                check(code, "graph_lite_set_string")
            }
        }
    }

    pub fn property_kind(&self, kind: Kind, owner: Id, key: &str) -> Result<ValueKind> {
        let key = c_text(key, "graph_lite_property_kind")?;
        let mut out: c_int = 0;
        // SAFETY: a live handle, a NUL-terminated key, a valid out-pointer.
        let code = unsafe {
            sys::graph_lite_property_kind(
                self.as_ptr(),
                kind as c_int,
                owner,
                key.as_ptr(),
                &mut out,
            )
        };
        check(code, "graph_lite_property_kind")?;
        match out {
            0 => Ok(ValueKind::Int),
            1 => Ok(ValueKind::Double),
            2 => Ok(ValueKind::Bool),
            3 => Ok(ValueKind::String),
            _ => Err(Error::refused(
                "graph_lite_property_kind",
                "the library reported a value kind this binding predates",
            )),
        }
    }

    /// Reads a property. A missing owner or key is `Status::NotFound`.
    pub fn get_property(&self, kind: Kind, owner: Id, key: &str) -> Result<Value> {
        let value_kind = self.property_kind(kind, owner, key)?;
        let (graph, kind) = (self.as_ptr(), kind as c_int);
        let key = c_text(key, "graph_lite_property_kind")?;
        // SAFETY (each arm): a live handle, a NUL-terminated key, valid out-pointers.
        match value_kind {
            ValueKind::Int => {
                let mut out = 0i64;
                let code =
                    unsafe { sys::graph_lite_get_int(graph, kind, owner, key.as_ptr(), &mut out) };
                check(code, "graph_lite_get_int").map(|()| Value::Int(out))
            }
            ValueKind::Double => {
                let mut out = 0f64;
                let code = unsafe {
                    sys::graph_lite_get_double(graph, kind, owner, key.as_ptr(), &mut out)
                };
                check(code, "graph_lite_get_double").map(|()| Value::Double(out))
            }
            ValueKind::Bool => {
                let mut out: c_int = 0;
                let code =
                    unsafe { sys::graph_lite_get_bool(graph, kind, owner, key.as_ptr(), &mut out) };
                check(code, "graph_lite_get_bool").map(|()| Value::Bool(out != 0))
            }
            ValueKind::String => {
                let mut length = 0usize;
                let probe = unsafe {
                    sys::graph_lite_get_string(
                        graph,
                        kind,
                        owner,
                        key.as_ptr(),
                        std::ptr::null_mut(),
                        0,
                        &mut length,
                    )
                };
                if probe != sys::GRAPH_LITE_ERR_BUFFER_TOO_SMALL {
                    check(probe, "graph_lite_get_string")?;
                }
                let mut buffer = vec![0u8; length + 1];
                let code = unsafe {
                    sys::graph_lite_get_string(
                        graph,
                        kind,
                        owner,
                        key.as_ptr(),
                        buffer.as_mut_ptr().cast(),
                        buffer.len(),
                        &mut length,
                    )
                };
                check(code, "graph_lite_get_string")?;
                buffer.truncate(length);
                String::from_utf8(buffer).map(Value::String).map_err(|_| {
                    Error::refused(
                        "graph_lite_get_string",
                        "the stored string is not valid UTF-8",
                    )
                })
            }
        }
    }

    pub fn remove_property(&mut self, kind: Kind, owner: Id, key: &str) -> Result<()> {
        let key = c_text(key, "graph_lite_remove_property")?;
        // SAFETY: a live handle and a NUL-terminated key.
        let code = unsafe {
            sys::graph_lite_remove_property(self.as_ptr(), kind as c_int, owner, key.as_ptr())
        };
        check(code, "graph_lite_remove_property")
    }
}
