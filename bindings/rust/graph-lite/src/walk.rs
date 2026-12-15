//! Cursors, traversals, tag-set filters and path queries.

use std::ffi::c_int;
use std::ptr::{self, NonNull};

use graph_lite_sys as sys;

use crate::error::{check, fill_ids, Error, Result, Status};
use crate::graph::Graph;
use crate::{Id, Tag};

/// What a cursor iterates.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CursorKind {
    Nodes = 0,
    Edges = 1,
    OutEdges = 2,
    InEdges = 3,
    OutNeighbors = 4,
    InNeighbors = 5,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Order {
    #[default]
    BreadthFirst = 0,
    DepthFirst = 1,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Direction {
    #[default]
    Forward = 0,
    Reverse = 1,
}

/// A set of admitted node tags and admitted edge tags. Empty admits all.
#[derive(Debug)]
pub struct Filter {
    raw: NonNull<sys::graph_lite_filter>,
}

// SAFETY: the calls that take a filter only read it, and building one needs
// `&mut self`, so a shared filter is never written.
unsafe impl Send for Filter {}
unsafe impl Sync for Filter {}

impl Drop for Filter {
    fn drop(&mut self) {
        // SAFETY: `raw` came from the library and is released exactly once.
        unsafe { sys::graph_lite_filter_destroy(self.raw.as_ptr()) }
    }
}

impl Filter {
    pub fn new() -> Result<Self> {
        let mut out = ptr::null_mut();
        // SAFETY: `out` is a valid out-pointer.
        check(
            unsafe { sys::graph_lite_filter_create(&mut out) },
            "graph_lite_filter_create",
        )?;
        Ok(Self {
            raw: NonNull::new(out).expect("the library sets the handle on success"),
        })
    }

    /// A filter admitting exactly these node tags and edge tags.
    pub fn with_tags(node_tags: &[Tag], edge_tags: &[Tag]) -> Result<Self> {
        let mut filter = Self::new()?;
        for &tag in node_tags {
            filter.add_node_tag(tag)?;
        }
        for &tag in edge_tags {
            filter.add_edge_tag(tag)?;
        }
        Ok(filter)
    }

    pub fn add_node_tag(&mut self, tag: Tag) -> Result<()> {
        // SAFETY: a live handle.
        let code = unsafe { sys::graph_lite_filter_add_node_tag(self.raw.as_ptr(), tag) };
        check(code, "graph_lite_filter_add_node_tag")
    }

    pub fn add_edge_tag(&mut self, tag: Tag) -> Result<()> {
        // SAFETY: a live handle.
        let code = unsafe { sys::graph_lite_filter_add_edge_tag(self.raw.as_ptr(), tag) };
        check(code, "graph_lite_filter_add_edge_tag")
    }

    pub(crate) fn as_ptr(&self) -> *const sys::graph_lite_filter {
        self.raw.as_ptr()
    }
}

/// The NULL-able pointer of an optional filter.
pub(crate) fn filter_ptr(filter: Option<&Filter>) -> *const sys::graph_lite_filter {
    filter.map_or(ptr::null(), Filter::as_ptr)
}

/// Which tags a walk admits: one exact tag each, or a [`Filter`] — not both.
/// The start node is always admitted.
#[derive(Debug, Clone, Copy, Default)]
pub struct Tags<'a> {
    pub node_tag: Option<Tag>,
    pub edge_tag: Option<Tag>,
    pub filter: Option<&'a Filter>,
}

impl Tags<'_> {
    fn refuse_both(&self, operation: &'static str) -> Result<()> {
        if self.filter.is_some() && (self.node_tag.is_some() || self.edge_tag.is_some()) {
            return Err(Error::refused(
                operation,
                "set either filter or node_tag/edge_tag, not both",
            ));
        }
        Ok(())
    }

    /// The four single-tag arguments: flag, tag, flag, tag.
    fn single(&self) -> (c_int, Tag, c_int, Tag) {
        (
            c_int::from(self.node_tag.is_some()),
            self.node_tag.unwrap_or(0),
            c_int::from(self.edge_tag.is_some()),
            self.edge_tag.unwrap_or(0),
        )
    }
}

/// How [`Graph::traverse`] walks. `Walk::default()` is breadth-first, forward,
/// unfiltered and unlimited.
#[derive(Debug, Clone, Copy, Default)]
pub struct Walk<'a> {
    pub order: Order,
    pub direction: Direction,
    pub tags: Tags<'a>,
    pub max_depth: Option<u64>,
    pub max_results: Option<u64>,
}

/// Ids copied at open: independent of later changes to the graph, which it
/// may outlive.
#[derive(Debug)]
pub struct Cursor {
    raw: NonNull<sys::graph_lite_cursor>,
}

// SAFETY: a cursor owns its copied ids and has no thread affinity.
unsafe impl Send for Cursor {}

impl Drop for Cursor {
    fn drop(&mut self) {
        // SAFETY: `raw` came from the library and is released exactly once.
        unsafe { sys::graph_lite_cursor_destroy(self.raw.as_ptr()) }
    }
}

impl Cursor {
    /// Every remaining id, in one call.
    pub fn drain(&mut self) -> Result<Vec<Id>> {
        fill_ids("graph_lite_cursor_drain", 0, |buffer, capacity, count| {
            // SAFETY: a live handle; `buffer` holds `capacity` ids or is NULL with 0.
            unsafe { sys::graph_lite_cursor_drain(self.raw.as_ptr(), buffer, capacity, count) }
        })
    }
}

impl Iterator for Cursor {
    type Item = Id;

    fn next(&mut self) -> Option<Id> {
        let mut id = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_cursor_next(self.raw.as_ptr(), &mut id) };
        next_id(code, id, "graph_lite_cursor_next")
    }
}

/// Node ids of a walk computed at open.
#[derive(Debug)]
pub struct Traversal {
    raw: NonNull<sys::graph_lite_traversal>,
}

// SAFETY: a traversal owns its computed result and has no thread affinity.
unsafe impl Send for Traversal {}

impl Drop for Traversal {
    fn drop(&mut self) {
        // SAFETY: `raw` came from the library and is released exactly once.
        unsafe { sys::graph_lite_traversal_destroy(self.raw.as_ptr()) }
    }
}

impl Traversal {
    /// True when a depth or result limit cut the walk short.
    pub fn partial(&self) -> bool {
        let mut partial: c_int = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_traversal_partial(self.raw.as_ptr(), &mut partial) };
        check(code, "graph_lite_traversal_partial")
            .expect("reading a live traversal's partial flag cannot fail");
        partial != 0
    }
}

impl Iterator for Traversal {
    type Item = Id;

    fn next(&mut self) -> Option<Id> {
        let mut id = 0;
        // SAFETY: a live handle and a valid out-pointer.
        let code = unsafe { sys::graph_lite_traversal_next(self.raw.as_ptr(), &mut id) };
        next_id(code, id, "graph_lite_traversal_next")
    }
}

/// END is the end of iteration; with a live handle no other failure exists.
fn next_id(code: c_int, id: Id, operation: &'static str) -> Option<Id> {
    if code == sys::GRAPH_LITE_ERR_END {
        return None;
    }
    if let Err(error) = check(code, operation) {
        panic!("{error}: advancing a live handle cannot fail");
    }
    Some(id)
}

/// NO_PATH is an answer, not a failure.
fn path(found: Result<Vec<Id>>) -> Result<Option<Vec<Id>>> {
    match found {
        Ok(nodes) => Ok(Some(nodes)),
        Err(error) if error.status == Status::NoPath => Ok(None),
        Err(error) => Err(error),
    }
}

impl Graph {
    /// A cursor over ids of `kind`; `node` is ignored for `Nodes` and `Edges`.
    pub fn cursor(&self, kind: CursorKind, node: Id) -> Result<Cursor> {
        let mut out = ptr::null_mut();
        // SAFETY: a live handle and a valid out-pointer.
        let code =
            unsafe { sys::graph_lite_cursor_open(self.as_ptr(), kind as c_int, node, &mut out) };
        check(code, "graph_lite_cursor_open")?;
        Ok(Cursor {
            raw: NonNull::new(out).expect("the library sets the handle on success"),
        })
    }

    /// Every node id, ascending.
    pub fn nodes(&self) -> Result<Cursor> {
        self.cursor(CursorKind::Nodes, 0)
    }

    /// Every edge id, ascending.
    pub fn edges(&self) -> Result<Cursor> {
        self.cursor(CursorKind::Edges, 0)
    }

    /// Walks from `start`, yielding each admitted node once.
    pub fn traverse(&self, start: Id, walk: &Walk<'_>) -> Result<Traversal> {
        let (order, direction) = (walk.order as c_int, walk.direction as c_int);
        let depth = walk.max_depth.unwrap_or(u64::MAX);
        let results = walk.max_results.unwrap_or(u64::MAX);
        let mut out = ptr::null_mut();
        let operation = if let Some(filter) = walk.tags.filter {
            walk.tags
                .refuse_both("graph_lite_traversal_open_filtered")?;
            // SAFETY: live handles and a valid out-pointer.
            let code = unsafe {
                sys::graph_lite_traversal_open_filtered(
                    self.as_ptr(),
                    start,
                    order,
                    direction,
                    filter.as_ptr(),
                    depth,
                    results,
                    &mut out,
                )
            };
            check(code, "graph_lite_traversal_open_filtered")
        } else {
            let (by_node, node_tag, by_edge, edge_tag) = walk.tags.single();
            // SAFETY: a live handle and a valid out-pointer.
            let code = unsafe {
                sys::graph_lite_traversal_open(
                    self.as_ptr(),
                    start,
                    order,
                    direction,
                    by_node,
                    node_tag,
                    by_edge,
                    edge_tag,
                    depth,
                    results,
                    &mut out,
                )
            };
            check(code, "graph_lite_traversal_open")
        };
        operation?;
        Ok(Traversal {
            raw: NonNull::new(out).expect("the library sets the handle on success"),
        })
    }

    /// One admissible path as node ids, or `None` when there is none.
    pub fn any_path(
        &self,
        start: Id,
        target: Id,
        direction: Direction,
        node_tag: Option<Tag>,
        edge_tag: Option<Tag>,
    ) -> Result<Option<Vec<Id>>> {
        let (by_node, node_tag, by_edge, edge_tag) = Tags {
            node_tag,
            edge_tag,
            filter: None,
        }
        .single();
        path(fill_ids(
            "graph_lite_any_path",
            16,
            |buffer, capacity, count| {
                // SAFETY: a live handle; `buffer` holds `capacity` ids or is NULL with 0.
                unsafe {
                    sys::graph_lite_any_path(
                        self.as_ptr(),
                        start,
                        target,
                        direction as c_int,
                        by_node,
                        node_tag,
                        by_edge,
                        edge_tag,
                        buffer,
                        capacity,
                        count,
                    )
                }
            },
        ))
    }

    /// A path with the fewest edges, or `None` when there is none.
    pub fn shortest_path(
        &self,
        start: Id,
        target: Id,
        direction: Direction,
        tags: &Tags<'_>,
    ) -> Result<Option<Vec<Id>>> {
        if let Some(filter) = tags.filter {
            tags.refuse_both("graph_lite_shortest_path_filtered")?;
            return path(fill_ids(
                "graph_lite_shortest_path_filtered",
                16,
                |buffer, capacity, count| {
                    // SAFETY: live handles; `buffer` holds `capacity` ids or is NULL with 0.
                    unsafe {
                        sys::graph_lite_shortest_path_filtered(
                            self.as_ptr(),
                            start,
                            target,
                            direction as c_int,
                            filter.as_ptr(),
                            buffer,
                            capacity,
                            count,
                        )
                    }
                },
            ));
        }
        let (by_node, node_tag, by_edge, edge_tag) = tags.single();
        path(fill_ids(
            "graph_lite_shortest_path",
            16,
            |buffer, capacity, count| {
                // SAFETY: a live handle; `buffer` holds `capacity` ids or is NULL with 0.
                unsafe {
                    sys::graph_lite_shortest_path(
                        self.as_ptr(),
                        start,
                        target,
                        direction as c_int,
                        by_node,
                        node_tag,
                        by_edge,
                        edge_tag,
                        buffer,
                        capacity,
                        count,
                    )
                }
            },
        ))
    }
}
