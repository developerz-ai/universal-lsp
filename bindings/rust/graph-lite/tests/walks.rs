//! Cursors, traversals, paths and algorithms, against the real library.

mod common;

use std::collections::BTreeMap;

use common::{chain, Outcome};
use graph_lite::{CursorKind, Direction, Filter, Graph, Id, Order, Pagerank, Status, Tags, Walk};

#[test]
fn cursors_iterate_drain_and_outlive_the_graph() -> Outcome {
    let mut g = Graph::new()?;
    let nodes = chain(&mut g, 4)?;
    assert_eq!(g.nodes()?.collect::<Vec<_>>(), nodes);
    assert_eq!(g.edges()?.count(), 3);
    assert_eq!(
        g.cursor(CursorKind::OutNeighbors, nodes[0])?
            .collect::<Vec<_>>(),
        [nodes[1]]
    );
    assert_eq!(
        g.cursor(CursorKind::InNeighbors, nodes[1])?
            .collect::<Vec<_>>(),
        [nodes[0]]
    );
    assert_eq!(
        g.cursor(CursorKind::OutEdges, nodes[0])?
            .collect::<Vec<_>>(),
        g.out_edges(nodes[0])?
    );
    assert_eq!(
        g.cursor(CursorKind::InEdges, nodes[1])?.collect::<Vec<_>>(),
        g.in_edges(nodes[1])?
    );
    let mut cursor = g.nodes()?;
    assert_eq!(cursor.next(), Some(nodes[0]));
    assert_eq!(cursor.drain()?, nodes[1..]);
    assert!(cursor.drain()?.is_empty());
    assert_eq!(cursor.next(), None);
    let survivor = g.nodes()?;
    assert_eq!(
        g.cursor(CursorKind::OutEdges, 99).unwrap_err().status,
        Status::NotFound
    );
    drop(g);
    assert_eq!(survivor.collect::<Vec<_>>(), nodes);
    Ok(())
}

#[test]
fn traversal_orders_limits_and_filters() -> Outcome {
    let mut g = Graph::new()?;
    let (root, left, right, leaf) = (
        g.add_node(1)?,
        g.add_node(1)?,
        g.add_node(2)?,
        g.add_node(1)?,
    );
    g.add_edge(root, left, 10)?;
    g.add_edge(root, right, 20)?;
    g.add_edge(left, leaf, 10)?;
    let walk =
        |g: &Graph, start, walk: Walk<'_>| g.traverse(start, &walk).map(|t| t.collect::<Vec<_>>());
    assert_eq!(walk(&g, root, Walk::default())?, [root, left, right, leaf]);
    let mut depth_first = walk(
        &g,
        root,
        Walk {
            order: Order::DepthFirst,
            ..Walk::default()
        },
    )?;
    depth_first.sort_unstable();
    assert_eq!(depth_first, [root, left, right, leaf]);
    let reverse = Walk {
        direction: Direction::Reverse,
        ..Walk::default()
    };
    assert_eq!(walk(&g, leaf, reverse)?, [leaf, left, root]);
    let by_edge = Tags {
        edge_tag: Some(10),
        ..Tags::default()
    };
    assert_eq!(
        walk(
            &g,
            root,
            Walk {
                tags: by_edge,
                ..Walk::default()
            }
        )?,
        [root, left, leaf]
    );
    let by_node = Tags {
        node_tag: Some(2),
        ..Tags::default()
    };
    assert_eq!(
        walk(
            &g,
            root,
            Walk {
                tags: by_node,
                ..Walk::default()
            }
        )?,
        [root, right]
    );

    let mut limited = g.traverse(
        root,
        &Walk {
            max_depth: Some(1),
            ..Walk::default()
        },
    )?;
    assert_eq!(limited.by_ref().collect::<Vec<_>>(), [root, left, right]);
    assert!(limited.partial());
    let mut whole = g.traverse(root, &Walk::default())?;
    assert_eq!(whole.by_ref().count(), 4);
    assert!(!whole.partial());
    assert_eq!(
        g.traverse(
            root,
            &Walk {
                max_results: Some(2),
                ..Walk::default()
            }
        )?
        .count(),
        2
    );

    let only = Filter::with_tags(&[1], &[10, 20])?;
    let filtered = Tags {
        filter: Some(&only),
        ..Tags::default()
    };
    assert_eq!(
        walk(
            &g,
            root,
            Walk {
                tags: filtered,
                ..Walk::default()
            }
        )?,
        [root, left, leaf]
    );
    let both = Tags {
        filter: Some(&only),
        node_tag: Some(1),
        ..Tags::default()
    };
    let refused = g
        .traverse(
            root,
            &Walk {
                tags: both,
                ..Walk::default()
            },
        )
        .unwrap_err();
    assert_eq!(refused.status, Status::InvalidArgument);
    assert_eq!(
        g.traverse(99, &Walk::default()).unwrap_err().status,
        Status::NotFound
    );
    Ok(())
}

#[test]
fn paths() -> Outcome {
    let mut g = Graph::new()?;
    let nodes = chain(&mut g, 40)?;
    let (first, last) = (nodes[0], nodes[39]);
    g.add_edge(first, last, 99)?;
    let forward = Direction::Forward;
    let by_edge = Tags {
        edge_tag: Some(10),
        ..Tags::default()
    };
    assert_eq!(
        g.shortest_path(first, last, forward, &Tags::default())?,
        Some(vec![first, last])
    );
    assert_eq!(
        g.shortest_path(first, last, forward, &by_edge)?.as_ref(),
        Some(&nodes)
    );
    let reversed: Vec<Id> = nodes.iter().rev().copied().collect();
    assert_eq!(
        g.shortest_path(last, first, Direction::Reverse, &by_edge)?,
        Some(reversed)
    );
    let found = g
        .any_path(first, last, forward, None, None)?
        .expect("a path exists");
    assert_eq!((found[0], found[found.len() - 1]), (first, last));
    assert_eq!(
        g.any_path(first, last, forward, None, Some(10))?.as_ref(),
        Some(&nodes)
    );
    assert_eq!(
        g.shortest_path(last, first, forward, &Tags::default())?,
        None
    );
    assert_eq!(g.any_path(last, first, forward, None, None)?, None);
    let only = Filter::with_tags(&[], &[10])?;
    let filtered = Tags {
        filter: Some(&only),
        ..Tags::default()
    };
    assert_eq!(
        g.shortest_path(first, last, forward, &filtered)?.as_ref(),
        Some(&nodes)
    );
    let none = Filter::with_tags(&[], &[12345])?;
    let blocked = Tags {
        filter: Some(&none),
        ..Tags::default()
    };
    assert_eq!(g.shortest_path(first, last, forward, &blocked)?, None);
    let missing = g
        .shortest_path(first, 9999, forward, &Tags::default())
        .unwrap_err();
    assert_eq!(missing.status, Status::NotFound);
    Ok(())
}

#[test]
fn algorithms() -> Outcome {
    let empty = Graph::new()?;
    assert!(empty.pagerank(&Pagerank::default())?.is_empty());
    assert_eq!(empty.strongly_connected_components(None)?.count, 0);
    assert!(empty
        .k_hop_count(&[], None, Direction::Forward, None)?
        .is_empty());

    let mut star = Graph::new()?;
    let hub = star.add_node(1)?;
    let spokes = (0..4)
        .map(|_| star.add_node(1))
        .collect::<Result<Vec<_>, _>>()?;
    for &spoke in &spokes {
        star.add_edge(spoke, hub, 1)?;
    }
    let scores = star.pagerank(&Pagerank::default())?;
    assert!((scores.values().sum::<f32>() - 1.0).abs() < 1e-4);
    assert!(spokes.iter().all(|spoke| scores[&hub] > scores[spoke]));
    let seeds = [spokes[0]];
    let seeded = star.pagerank(&Pagerank {
        seeds: &seeds,
        tolerance: 0.0,
        ..Pagerank::default()
    })?;
    assert!(seeded[&spokes[0]] > seeded[&spokes[1]]);
    let missing = star
        .pagerank(&Pagerank {
            seeds: &[9999],
            ..Pagerank::default()
        })
        .unwrap_err();
    assert_eq!(missing.status, Status::NotFound);
    let invalid = star
        .pagerank(&Pagerank {
            damping: 1.5,
            ..Pagerank::default()
        })
        .unwrap_err();
    assert_eq!(invalid.status, Status::InvalidArgument);

    let mut g = Graph::new()?;
    let nodes = chain(&mut g, 3)?;
    let (a, b, c) = (nodes[0], nodes[1], nodes[2]);
    g.add_edge(c, a, 10)?;
    let lone = g.add_node(2)?;
    let d = g.add_node(1)?;
    g.add_edge(c, d, 10)?;
    let strong = g.strongly_connected_components(None)?;
    assert_eq!(strong.count, 3);
    assert_eq!(
        strong.labels,
        BTreeMap::from([(a, a), (b, a), (c, a), (lone, lone), (d, d)])
    );
    let weak = g.weakly_connected_components(None)?;
    assert_eq!((weak.count, weak.labels[&d]), (2, a));
    let communities = g.label_propagation(None, 20)?;
    assert_eq!(communities.labels.len(), 5);
    let only = Filter::with_tags(&[2], &[])?;
    let filtered = g.weakly_connected_components(Some(&only))?;
    let ranked = g.pagerank(&Pagerank {
        filter: Some(&only),
        ..Pagerank::default()
    })?;
    assert_eq!(ranked.keys().copied().collect::<Vec<_>>(), [lone]);
    assert_eq!(
        (filtered.count, filtered.labels),
        (1, BTreeMap::from([(lone, lone)]))
    );

    assert_eq!(
        g.k_hop_count(&[a, d], Some(1), Direction::Forward, None)?,
        [1, 0]
    );
    assert_eq!(g.k_hop_count(&[a], None, Direction::Forward, None)?, [3]);
    assert_eq!(g.k_hop_count(&[d], None, Direction::Reverse, None)?, [3]);
    let absent = g
        .k_hop_count(&[9999], None, Direction::Forward, None)
        .unwrap_err();
    assert_eq!(absent.status, Status::NotFound);
    Ok(())
}
