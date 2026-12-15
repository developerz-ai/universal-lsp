//! Whole-graph algorithms over the subgraph a filter admits.

use std::collections::BTreeMap;
use std::ffi::c_int;
use std::ptr;

use graph_lite_sys as sys;

use crate::error::{check, Result};
use crate::graph::Graph;
use crate::walk::{filter_ptr, Direction, Filter};
use crate::Id;

/// Options for [`Graph::pagerank`]. `Pagerank::default()` is classic PageRank:
/// damping 0.85, at most 100 rounds, tolerance 1e-6, uniform teleport.
#[derive(Debug, Clone, Copy)]
pub struct Pagerank<'a> {
    pub filter: Option<&'a Filter>,
    pub damping: f64,
    pub max_iterations: u32,
    pub tolerance: f64,
    /// Non-empty makes it personalized: teleport is uniform over these nodes.
    pub seeds: &'a [Id],
}

impl Default for Pagerank<'_> {
    fn default() -> Self {
        Self {
            filter: None,
            damping: 0.85,
            max_iterations: 100,
            tolerance: 1e-6,
            seeds: &[],
        }
    }
}

/// `labels` maps each node id to its group's label (a node id); `count` is the
/// number of distinct groups.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Partition {
    pub labels: BTreeMap<Id, Id>,
    pub count: u64,
}

/// Runs a per-node algorithm into buffers sized for the admitted nodes only.
/// `run(ids, values, capacity, count)` is one ABI call; the first, with NULL
/// buffers and capacity 0, is the ABI's size query and computes nothing.
fn sized<V: Clone + Default>(
    operation: &'static str,
    mut run: impl FnMut(*mut Id, *mut V, u64, *mut u64) -> c_int,
) -> Result<Vec<(Id, V)>> {
    let mut count = 0u64;
    let probe = run(ptr::null_mut(), ptr::null_mut(), 0, &mut count);
    if probe != sys::GRAPH_LITE_ERR_BUFFER_TOO_SMALL {
        check(probe, operation)?;
        return Ok(Vec::new());
    }
    let capacity = usize::try_from(count).expect("a node count fits the address space");
    let (mut ids, mut values) = (vec![0u64; capacity], vec![V::default(); capacity]);
    let code = run(
        ids.as_mut_ptr(),
        values.as_mut_ptr(),
        capacity as u64,
        &mut count,
    );
    check(code, operation)?;
    Ok(ids.into_iter().zip(values).take(count as usize).collect())
}

impl Graph {
    /// Scores by node id.
    pub fn pagerank(&self, options: &Pagerank<'_>) -> Result<BTreeMap<Id, f32>> {
        let seeds = if options.seeds.is_empty() {
            ptr::null()
        } else {
            options.seeds.as_ptr()
        };
        let scores = sized(
            "graph_lite_pagerank",
            |ids, scores: *mut f32, capacity, count| {
                // SAFETY: a live handle; the seed array holds `seeds.len()` ids, the
                // result arrays `capacity` entries each, or they are NULL with 0.
                unsafe {
                    sys::graph_lite_pagerank(
                        self.as_ptr(),
                        filter_ptr(options.filter),
                        options.damping,
                        options.max_iterations,
                        options.tolerance,
                        seeds,
                        options.seeds.len() as u64,
                        ids,
                        scores,
                        capacity,
                        count,
                    )
                }
            },
        )?;
        Ok(scores.into_iter().collect())
    }

    /// Each node's component, named by its smallest node id.
    pub fn strongly_connected_components(&self, filter: Option<&Filter>) -> Result<Partition> {
        partition("graph_lite_scc", |ids, labels, capacity, count, groups| {
            // SAFETY: see `partition`.
            unsafe {
                sys::graph_lite_scc(
                    self.as_ptr(),
                    filter_ptr(filter),
                    ids,
                    labels,
                    capacity,
                    count,
                    groups,
                )
            }
        })
    }

    /// As strongly connected, with edge direction ignored.
    pub fn weakly_connected_components(&self, filter: Option<&Filter>) -> Result<Partition> {
        partition("graph_lite_wcc", |ids, labels, capacity, count, groups| {
            // SAFETY: see `partition`.
            unsafe {
                sys::graph_lite_wcc(
                    self.as_ptr(),
                    filter_ptr(filter),
                    ids,
                    labels,
                    capacity,
                    count,
                    groups,
                )
            }
        })
    }

    /// Communities by label propagation.
    pub fn label_propagation(
        &self,
        filter: Option<&Filter>,
        max_iterations: u32,
    ) -> Result<Partition> {
        partition(
            "graph_lite_label_propagation",
            |ids, labels, capacity, count, groups| {
                // SAFETY: see `partition`.
                unsafe {
                    sys::graph_lite_label_propagation(
                        self.as_ptr(),
                        filter_ptr(filter),
                        max_iterations,
                        ids,
                        labels,
                        capacity,
                        count,
                        groups,
                    )
                }
            },
        )
    }

    /// For each start, how many distinct nodes are within `max_hops` steps;
    /// `None` is unbounded reach.
    pub fn k_hop_count(
        &self,
        starts: &[Id],
        max_hops: Option<u32>,
        direction: Direction,
        filter: Option<&Filter>,
    ) -> Result<Vec<u64>> {
        if starts.is_empty() {
            return Ok(Vec::new());
        }
        let mut counts = vec![0u64; starts.len()];
        // SAFETY: a live handle; `starts` and `counts` hold `starts.len()` entries.
        let code = unsafe {
            sys::graph_lite_k_hop_count(
                self.as_ptr(),
                filter_ptr(filter),
                direction as c_int,
                starts.as_ptr(),
                starts.len() as u64,
                max_hops.unwrap_or(u32::MAX),
                counts.as_mut_ptr(),
            )
        };
        check(code, "graph_lite_k_hop_count").map(|()| counts)
    }
}

/// Calls one labelling algorithm with two result arrays of `capacity` entries
/// (NULL with capacity 0 for the size query) and two out-pointers.
fn partition(
    operation: &'static str,
    mut call: impl FnMut(*mut Id, *mut Id, u64, *mut u64, *mut u64) -> c_int,
) -> Result<Partition> {
    let mut groups = 0u64;
    let labels = sized(operation, |ids, labels: *mut Id, capacity, count| {
        call(ids, labels, capacity, count, &mut groups)
    })?;
    Ok(Partition {
        labels: labels.into_iter().collect(),
        count: groups,
    })
}
