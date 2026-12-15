//! Links the graph-lite shared library.
//!
//! `GRAPH_LITE_LIBRARY` names the library FILE, and that exact file is linked —
//! not whichever `libgraph-lite.*` the linker would find by name beside it.
//! Unset, the linker's own search has to find `graph-lite`.
//!
//! At run time the loader resolves the library by the name recorded in it, so
//! its directory must be on the loader's path (`LD_LIBRARY_PATH`,
//! `DYLD_LIBRARY_PATH` or `PATH`) unless the library is installed.

use std::env;
use std::path::PathBuf;

fn main() {
    println!("cargo:rerun-if-env-changed=GRAPH_LITE_LIBRARY");
    let Some(library) = env::var_os("GRAPH_LITE_LIBRARY") else {
        println!("cargo:rustc-link-lib=dylib=graph-lite");
        return;
    };
    let library = PathBuf::from(library);
    let (Some(directory), Some(file)) = (
        library.parent(),
        library.file_name().and_then(|f| f.to_str()),
    ) else {
        panic!(
            "GRAPH_LITE_LIBRARY is '{}', which names no file.",
            library.display()
        );
    };
    if !library.is_file() {
        panic!(
            "GRAPH_LITE_LIBRARY is '{}', which is not a file. Set it to the full path of the \
             built graph-lite shared library.",
            library.display()
        );
    }
    println!("cargo:rerun-if-changed={}", library.display());
    println!("cargo:rustc-link-search=native={}", directory.display());
    if env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        // A DLL is linked through its import library, which is found by name
        // only: a file under any other name cannot be honored.
        if file != "graph-lite.dll" {
            panic!(
                "GRAPH_LITE_LIBRARY is '{}'. On Windows the library is linked by name through \
                 graph-lite.lib, so the file must be named graph-lite.dll.",
                library.display()
            );
        }
        println!("cargo:rustc-link-lib=dylib=graph-lite");
    } else {
        // +verbatim: this file name as it is, no `lib` prefix or suffix guessed.
        println!("cargo:rustc-link-lib=dylib:+verbatim={file}");
    }
}
