//! The library this test binary runs against is the file `GRAPH_LITE_LIBRARY`
//! names — not another build the linker or the loader found by name.

#![cfg(target_os = "linux")]

use std::fs;
use std::path::PathBuf;

#[test]
fn the_loaded_library_is_the_selected_file() -> Result<(), Box<dyn std::error::Error>> {
    // Unset means no file was selected: the linker's own search is the contract.
    let Some(selected) = std::env::var_os("GRAPH_LITE_LIBRARY") else {
        return Ok(());
    };
    let selected = fs::canonicalize(PathBuf::from(selected))?;
    graph_lite::version(); // a call, so the library is certainly mapped

    let maps = fs::read_to_string("/proc/self/maps")?;
    let mapped: Vec<&str> = maps
        .lines()
        .filter_map(|line| line.split_whitespace().nth(5))
        .collect();
    let selected_text = selected.to_str().ok_or("GRAPH_LITE_LIBRARY is not UTF-8")?;
    let look_alikes: Vec<&str> = {
        let mut found: Vec<&str> = mapped
            .iter()
            .copied()
            .filter(|path| path.contains("graph-lite") && path.contains(".so"))
            .collect();
        found.sort_unstable();
        found.dedup();
        found
    };
    assert!(
        mapped.contains(&selected_text),
        "GRAPH_LITE_LIBRARY selects {selected_text}, but the process loaded {look_alikes:?}. The \
         loader resolves the library by the name recorded in it: put the selected file's \
         directory first on the loader path, under that name."
    );
    Ok(())
}
