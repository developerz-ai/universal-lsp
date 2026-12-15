//! A scratch directory for one test, removed on drop.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};

/// Owns a directory THIS process created. It never adopts an existing one:
/// dropping an adopted directory would delete someone else's files.
pub struct Scratch(PathBuf);

impl Scratch {
    pub fn new(name: &str) -> io::Result<Self> {
        Self::new_in(&std::env::temp_dir(), name)
    }

    /// Creates a new directory under `parent`, atomically: `create_dir` fails
    /// on a name that is taken, and the next name is tried instead.
    pub fn new_in(parent: &Path, name: &str) -> io::Result<Self> {
        let process = std::process::id();
        for attempt in 0u32.. {
            let directory = parent.join(format!("graph-lite-rs-{process}-{name}-{attempt}"));
            match fs::create_dir(&directory) {
                Ok(()) => return Ok(Self(directory)),
                Err(error) if error.kind() == io::ErrorKind::AlreadyExists => continue,
                Err(error) => return Err(error),
            }
        }
        unreachable!("the attempt counter does not run out")
    }

    pub fn path(&self) -> &Path {
        &self.0
    }

    pub fn file(&self, name: &str) -> PathBuf {
        self.0.join(name)
    }
}

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
