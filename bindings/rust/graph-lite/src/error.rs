//! Status codes and the error they become.

use std::ffi::{c_int, CStr};
use std::fmt;

use graph_lite_sys as sys;

pub type Result<T> = std::result::Result<T, Error>;

/// Why a call failed. The numbers are the C ABI's and never change meaning.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum Status {
    InvalidArgument,
    OutOfMemory,
    NotFound,
    Io,
    Corrupt,
    VersionMismatch,
    BufferTooSmall,
    NoPath,
    Unsupported,
    ReadOnly,
    /// A code from a library newer than this binding.
    Unknown(i32),
}

impl Status {
    pub(crate) fn from_code(code: c_int) -> Self {
        match code {
            sys::GRAPH_LITE_ERR_INVALID_ARGUMENT => Self::InvalidArgument,
            sys::GRAPH_LITE_ERR_OUT_OF_MEMORY => Self::OutOfMemory,
            sys::GRAPH_LITE_ERR_NOT_FOUND => Self::NotFound,
            sys::GRAPH_LITE_ERR_IO => Self::Io,
            sys::GRAPH_LITE_ERR_CORRUPT => Self::Corrupt,
            sys::GRAPH_LITE_ERR_VERSION_MISMATCH => Self::VersionMismatch,
            sys::GRAPH_LITE_ERR_BUFFER_TOO_SMALL => Self::BufferTooSmall,
            sys::GRAPH_LITE_ERR_NO_PATH => Self::NoPath,
            sys::GRAPH_LITE_ERR_UNSUPPORTED => Self::Unsupported,
            sys::GRAPH_LITE_ERR_READ_ONLY => Self::ReadOnly,
            other => Self::Unknown(other),
        }
    }

    /// The integer the C ABI uses for this status.
    pub fn code(self) -> i32 {
        match self {
            Self::InvalidArgument => sys::GRAPH_LITE_ERR_INVALID_ARGUMENT,
            Self::OutOfMemory => sys::GRAPH_LITE_ERR_OUT_OF_MEMORY,
            Self::NotFound => sys::GRAPH_LITE_ERR_NOT_FOUND,
            Self::Io => sys::GRAPH_LITE_ERR_IO,
            Self::Corrupt => sys::GRAPH_LITE_ERR_CORRUPT,
            Self::VersionMismatch => sys::GRAPH_LITE_ERR_VERSION_MISMATCH,
            Self::BufferTooSmall => sys::GRAPH_LITE_ERR_BUFFER_TOO_SMALL,
            Self::NoPath => sys::GRAPH_LITE_ERR_NO_PATH,
            Self::Unsupported => sys::GRAPH_LITE_ERR_UNSUPPORTED,
            Self::ReadOnly => sys::GRAPH_LITE_ERR_READ_ONLY,
            Self::Unknown(code) => code,
        }
    }
}

/// Human-readable text for a status code; never fails, even for an unknown one.
pub fn status_string(code: i32) -> String {
    // SAFETY: the library returns a static, NUL-terminated string for every code.
    unsafe { CStr::from_ptr(sys::graph_lite_status_string(code)) }
        .to_string_lossy()
        .into_owned()
}

/// A graph-lite call returned a non-OK status.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Error {
    pub status: Status,
    /// The C entry point that refused.
    pub operation: &'static str,
    /// The byte offset a save or load failed at.
    pub offset: Option<u64>,
    /// The zero-based operation a batch apply refused.
    pub batch_index: Option<u64>,
    /// Set when the binding refused the value before calling the library.
    pub(crate) reason: Option<&'static str>,
}

impl Error {
    pub(crate) fn new(code: c_int, operation: &'static str) -> Self {
        Self {
            status: Status::from_code(code),
            operation,
            offset: None,
            batch_index: None,
            reason: None,
        }
    }

    /// A value the C ABI cannot carry, refused before the call.
    pub(crate) fn refused(operation: &'static str, reason: &'static str) -> Self {
        Self {
            reason: Some(reason),
            ..Self::new(sys::GRAPH_LITE_ERR_INVALID_ARGUMENT, operation)
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let code = self.status.code();
        write!(
            f,
            "{}: {} (status {code}",
            self.operation,
            status_string(code)
        )?;
        if let Some(offset) = self.offset {
            write!(f, ", at byte offset {offset}")?;
        }
        if let Some(index) = self.batch_index {
            write!(f, ", at batch operation {index}")?;
        }
        if let Some(reason) = self.reason {
            write!(f, ": {reason}")?;
        }
        write!(f, ")")
    }
}

impl std::error::Error for Error {}

/// `Ok(())` for the OK status, the matching error otherwise.
pub(crate) fn check(code: c_int, operation: &'static str) -> Result<()> {
    if code == sys::GRAPH_LITE_OK {
        Ok(())
    } else {
        Err(Error::new(code, operation))
    }
}

/// Runs a caller-buffer id listing, growing the buffer to the size it asks for.
/// `call(buffer, capacity, count)` is one ABI call; NULL with capacity 0 is the
/// size query.
pub(crate) fn fill_ids(
    operation: &'static str,
    mut capacity: usize,
    mut call: impl FnMut(*mut u64, u64, *mut u64) -> c_int,
) -> Result<Vec<u64>> {
    loop {
        let mut buffer = vec![0u64; capacity];
        let pointer = if capacity == 0 {
            std::ptr::null_mut()
        } else {
            buffer.as_mut_ptr()
        };
        let mut count = 0u64;
        let code = call(pointer, capacity as u64, &mut count);
        let needed = usize::try_from(count).expect("an id count fits the address space");
        if code == sys::GRAPH_LITE_ERR_BUFFER_TOO_SMALL && needed > capacity {
            capacity = needed;
            continue;
        }
        check(code, operation)?;
        buffer.truncate(needed);
        return Ok(buffer);
    }
}
