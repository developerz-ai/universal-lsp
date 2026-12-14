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

/// A pointer for an input or result array; NULL when it is empty.
fn array_ptr<T>(values: &mut [T]) -> *mut T {
    if values.is_empty() {
        ptr::null_mut()
    } else {
        values.as_mut_ptr()
    }
}

impl Graph {
    /// Scores by node id.
    pub fn pagerank(&self, options: &Pagerank<'_>) -> Result<BTreeMap<Id, f32>> {
        let capacity = self.node_count();
        let (mut ids, mut scores) = (vec![0u64; capacity], vec![0f32; capacity]);
        let seeds = if options.seeds.is_empty() {
            ptr::null()
        } else {
            options.seeds.as_ptr()
        };
        let mut count = 0u64;
        // SAFETY: a live handle; the seed array holds `seeds.len()` ids, the result
        // arrays `capacity` entries each, or they are NULL with 0.
        let code = unsafe {
            sys::graph_lite_pagerank(
                self.as_ptr(),
                filter_ptr(options.filter),
                options.damping,
                options.max_iterations,
                options.tolerance,
                seeds,
                options.seeds.len() as u64,
                array_ptr(&mut ids),
                array_ptr(&mut scores),
                capacity as u64,
                &mut count,
            )
        };
        check(code, "graph_lite_pagerank")?;
        Ok(ids.into_iter().zip(scores).take(count as usize).collect())
    }

    /// Each node's component, named by its smallest node id.
    pub fn strongly_connected_components(&self, filter: Option<&Filter>) -> Result<Partition> {
        self.partition("graph_lite_scc", |ids, labels, capacity, count, groups| {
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
        self.partition("graph_lite_wcc", |ids, labels, capacity, count, groups| {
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
        self.partition(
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

    /// Calls one labelling algorithm with two result arrays of `node_count()`
    /// entries (NULL with capacity 0 for an empty graph) and two out-pointers.
    fn partition(
        &self,
        operation: &'static str,
        call: impl FnOnce(*mut Id, *mut Id, u64, *mut u64, *mut u64) -> c_int,
    ) -> Result<Partition> {
        let capacity = self.node_count();
        let (mut ids, mut labels) = (vec![0u64; capacity], vec![0u64; capacity]);
        let (mut count, mut groups) = (0u64, 0u64);
        let code = call(
            array_ptr(&mut ids),
            array_ptr(&mut labels),
            capacity as u64,
            &mut count,
            &mut groups,
        );
        check(code, operation)?;
        let labels = ids.into_iter().zip(labels).take(count as usize).collect();
        Ok(Partition {
            labels,
            count: groups,
        })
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
