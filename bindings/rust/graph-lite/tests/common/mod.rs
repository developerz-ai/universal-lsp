//! Shared by the test files: run against the real shared library.
//!
//! ```text
//! GRAPH_LITE_LIBRARY=/path/to/libgraph-lite.so LD_LIBRARY_PATH=/path/to cargo test
//! ```

use graph_lite::{Graph, Id};

pub type Outcome = Result<(), Box<dyn std::error::Error>>;

/// a -> b -> c ...; returns the node ids.
pub fn chain(graph: &mut Graph, length: usize) -> graph_lite::Result<Vec<Id>> {
    let nodes = (0..length)
        .map(|_| graph.add_node(1))
        .collect::<Result<Vec<_>, _>>()?;
    for pair in nodes.windows(2) {
        graph.add_edge(pair[0], pair[1], 10)?;
    }
    Ok(nodes)
}
