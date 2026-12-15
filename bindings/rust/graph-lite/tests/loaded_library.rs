//! The library this test binary runs against is the file `GRAPH_LITE_LIBRARY`
//! names — not another build the linker or the loader found by name.

#![cfg(target_os = "linux")]

use std::fs;
use std::path::PathBuf;

/// The pathname of one `/proc/self/maps` line, whole. The five fields before it
/// (range, permissions, offset, device, inode) never hold a `/`, and the
/// pathname runs to the end of the line, spaces included.
fn mapped_path(line: &str) -> Option<&str> {
    let path = &line[line.find('/')?..];
    Some(path.strip_suffix(" (deleted)").unwrap_or(path))
}

#[test]
fn a_mapped_pathname_keeps_its_spaces() {
    let spaced = "7f1c2a400000-7f1c2a5d2000 r-xp 00012000 08:01 5090   /tmp/graph builds/libgraph-lite.so.0.2.1";
    assert_eq!(
        mapped_path(spaced),
        Some("/tmp/graph builds/libgraph-lite.so.0.2.1")
    );
    let plain = "724a643a2000-724a643b7000 r--p 00000000 08:01 6200 /usr/lib/libz.so.1.3";
    assert_eq!(mapped_path(plain), Some("/usr/lib/libz.so.1.3"));
    let gone = "7f00-7f01 r-xp 00000000 08:01 7 /tmp/old lib.so (deleted)";
    assert_eq!(mapped_path(gone), Some("/tmp/old lib.so"));
    assert_eq!(
        mapped_path("7ffcf9fd2000-7ffcf9ff5000 rw-p 00000000 00:00 0   [stack]"),
        None
    );
    assert_eq!(
        mapped_path("724a6448b000-724a6448d000 rw-p 00000000 00:00 0 "),
        None
    );
}

#[test]
fn the_loaded_library_is_the_selected_file() -> Result<(), Box<dyn std::error::Error>> {
    // Unset means no file was selected: the linker's own search is the contract.
    let Some(selected) = std::env::var_os("GRAPH_LITE_LIBRARY") else {
        return Ok(());
    };
    let selected = fs::canonicalize(PathBuf::from(selected))?;
    graph_lite::version(); // a call, so the library is certainly mapped

    let maps = fs::read_to_string("/proc/self/maps")?;
    let mapped: Vec<&str> = maps.lines().filter_map(mapped_path).collect();
    let selected_text = selected.to_str().ok_or("GRAPH_LITE_LIBRARY is not UTF-8")?;
    let mut look_alikes: Vec<&str> = mapped
        .iter()
        .copied()
        .filter(|path| path.contains("graph-lite") && path.contains(".so"))
        .collect();
    look_alikes.sort_unstable();
    look_alikes.dedup();
    assert!(
        mapped.contains(&selected_text),
        "GRAPH_LITE_LIBRARY selects {selected_text}, but the process loaded {look_alikes:?}. The \
         loader resolves the library by the name recorded in it: put the selected file's \
         directory first on the loader path, under that name."
    );
    Ok(())
}
