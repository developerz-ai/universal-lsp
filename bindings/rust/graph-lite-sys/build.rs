//! Links the graph-lite shared library.
//!
//! `GRAPH_LITE_LIBRARY` names the library file; its directory joins the link
//! search path. Unset, the linker's own search has to find `graph-lite`. The
//! loader needs the same directory at run time (`LD_LIBRARY_PATH`,
//! `DYLD_LIBRARY_PATH` or `PATH`) unless the library is installed.

use std::env;
use std::path::PathBuf;

fn main() {
    println!("cargo:rerun-if-env-changed=GRAPH_LITE_LIBRARY");
    if let Some(library) = env::var_os("GRAPH_LITE_LIBRARY") {
        let library = PathBuf::from(library);
        let directory = match library.parent() {
            Some(parent) if library.is_file() => parent.to_path_buf(),
            _ => panic!(
                "GRAPH_LITE_LIBRARY is '{}', which is not a file. Set it to the full path of the \
                 built graph-lite shared library.",
                library.display()
            ),
        };
        println!("cargo:rustc-link-search=native={}", directory.display());
    }
    println!("cargo:rustc-link-lib=dylib=graph-lite");
}
