//! The model, properties, snapshots, batches and files, against the real library.

mod common;
mod scratch;

use std::fs;
use std::thread;

use common::{chain, Outcome};
use graph_lite::{Batch, Graph, Id, Kind, Status, Value, ValueKind, Walk};
use scratch::Scratch;

#[test]
fn version_matches_the_linked_library() -> Outcome {
    let (major, minor, patch) = graph_lite::version();
    assert_eq!(
        graph_lite::version_string(),
        format!("{major}.{minor}.{patch}")
    );
    graph_lite::check_version(major, minor, patch)?;
    let error = graph_lite::check_version(major, minor, patch + 1).unwrap_err();
    assert_eq!(error.status, Status::VersionMismatch);
    assert_eq!(error.status.code(), 6);
    assert!(graph_lite::format_version() >= 2);
    assert!(!graph_lite::status_string(3).is_empty());
    assert!(!graph_lite::status_string(12345).is_empty());
    Ok(())
}

#[test]
fn nodes_and_edges() -> Outcome {
    let mut g = Graph::new()?;
    let a = g.add_node(7)?;
    let b = g.add_node(u64::MAX)?;
    let edge = g.add_edge(a, b, 30)?;
    assert_eq!((g.node_count(), g.edge_count()), (2, 1));
    assert_eq!(g.node_tag(b)?, u64::MAX);
    let info = g.edge_info(edge)?;
    assert_eq!((info.source, info.target, info.tag), (a, b, 30));
    assert_eq!(g.out_edges(a)?, [edge]);
    assert_eq!(g.in_edges(b)?, [edge]);
    assert!(g.in_edges(a)?.is_empty());
    assert_eq!((g.out_degree(a)?, g.in_degree(a)?), (1, 0));
    assert_eq!(g.out_neighbors(a)?, [b]);
    assert_eq!(g.in_neighbors(b)?, [a]);
    assert!(g.memory_usage()? > 0);
    g.remove_edge(edge)?;
    assert_eq!(g.edge_count(), 0);
    g.remove_node(a)?;
    assert_eq!(g.node_count(), 1);
    Ok(())
}

#[test]
fn a_missing_id_is_not_found_with_its_status() -> Outcome {
    let mut g = Graph::new()?;
    let error = g.node_tag(99).unwrap_err();
    assert_eq!(error.status, Status::NotFound);
    assert_eq!(error.operation, "graph_lite_node_tag");
    assert!(error.to_string().contains("status 3"), "{error}");
    assert_eq!(g.remove_node(99).unwrap_err().status, Status::NotFound);
    assert_eq!(g.remove_edge(99).unwrap_err().status, Status::NotFound);
    assert_eq!(g.out_edges(99).unwrap_err().status, Status::NotFound);
    assert_eq!(g.out_neighbors(99).unwrap_err().status, Status::NotFound);
    assert_eq!(g.in_degree(99).unwrap_err().status, Status::NotFound);
    assert_eq!(g.edge_info(99).unwrap_err().status, Status::NotFound);
    Ok(())
}

#[test]
fn many_neighbors_grow_the_buffer() -> Outcome {
    let mut g = Graph::new()?;
    let hub = g.add_node(1)?;
    let spokes = (0..300)
        .map(|_| g.add_node(2))
        .collect::<Result<Vec<_>, _>>()?;
    let edges = spokes
        .iter()
        .map(|&s| g.add_edge(hub, s, 5))
        .collect::<Result<Vec<_>, _>>()?;
    assert_eq!(g.out_edges(hub)?, edges);
    let mut neighbors = g.out_neighbors(hub)?;
    neighbors.sort_unstable();
    assert_eq!(neighbors, spokes);
    Ok(())
}

#[test]
fn each_value_kind_round_trips() -> Outcome {
    let mut g = Graph::new()?;
    let node = g.add_node(1)?;
    let values = [
        ("int", Value::Int(i64::MIN)),
        ("double", Value::Double(2.5)),
        ("yes", Value::Bool(true)),
        ("no", Value::Bool(false)),
        ("text", Value::String("naïve 😀".into())),
        ("", Value::String("empty key".into())),
    ];
    for (key, value) in &values {
        g.set_property(Kind::Node, node, key, value.clone())?;
    }
    for (key, value) in &values {
        assert_eq!(&g.get_property(Kind::Node, node, key)?, value);
    }
    assert_eq!(g.property_kind(Kind::Node, node, "yes")?, ValueKind::Bool);
    assert_eq!(
        g.property_kind(Kind::Node, node, "text")?,
        ValueKind::String
    );

    let edge = g.add_edge(node, node, 3)?;
    g.set_property(Kind::Edge, edge, "weight", 1i64)?;
    g.set_property(Kind::Edge, edge, "weight", "heavy")?;
    assert_eq!(
        g.get_property(Kind::Edge, edge, "weight")?,
        Value::String("heavy".into())
    );
    g.remove_property(Kind::Edge, edge, "weight")?;
    assert_eq!(
        g.get_property(Kind::Edge, edge, "weight")
            .unwrap_err()
            .status,
        Status::NotFound
    );

    let refused = g.set_property(Kind::Node, node, "k", "a\0b").unwrap_err();
    assert_eq!(refused.status, Status::InvalidArgument);
    assert!(refused.to_string().contains("NUL"), "{refused}");
    assert_eq!(
        g.get_property(Kind::Node, node, "k").unwrap_err().status,
        Status::NotFound
    );
    Ok(())
}

#[test]
fn a_snapshot_stays_frozen_outlives_its_source_and_serves_threads() -> Outcome {
    let mut source = Graph::new()?;
    let nodes = chain(&mut source, 50)?;
    source.set_property(Kind::Node, nodes[0], "name", "before")?;
    let frozen = source.snapshot()?;
    source.add_node(2)?;
    source.set_property(Kind::Node, nodes[0], "name", "after")?;
    assert_eq!((source.node_count(), frozen.node_count()), (51, 50));
    drop(source);
    assert_eq!(
        frozen.get_property(Kind::Node, nodes[0], "name")?,
        Value::String("before".into())
    );
    let seen = thread::scope(|scope| {
        let workers: Vec<_> = (0..4)
            .map(|_| {
                scope.spawn(|| {
                    frozen
                        .traverse(nodes[0], &Walk::default())
                        .map(Iterator::collect)
                })
            })
            .collect();
        workers
            .into_iter()
            .map(|w| w.join().expect("a reader panicked"))
            .collect::<Vec<_>>()
    });
    for walked in seen {
        let walked: Vec<Id> = walked?;
        assert_eq!(walked, nodes);
    }
    Ok(())
}

#[test]
fn a_batch_applies_all_or_nothing() -> Outcome {
    let mut g = Graph::new()?;
    let reserved = g.reserve_node_ids(2)?;
    let (first, second) = (reserved.start, reserved.start + 1);
    let edge = g.reserve_edge_ids(1)?.start;
    let mut batch = Batch::new()?;
    assert!(batch.is_empty());
    batch
        .add_node(first, 1)?
        .add_node(second, 2)?
        .add_edge(edge, first, second, 9)?;
    batch
        .set_property(Kind::Node, first, "n", 5i64)?
        .set_property(Kind::Edge, edge, "w", 0.5)?;
    batch
        .set_property(Kind::Node, second, "ok", true)?
        .set_property(Kind::Node, second, "s", "text")?;
    assert_eq!(batch.len(), 7);
    g.apply(&batch)?;
    assert_eq!((g.node_count(), g.edge_count()), (2, 1));
    assert_eq!(g.get_property(Kind::Node, first, "n")?, Value::Int(5));
    assert_eq!(g.get_property(Kind::Edge, edge, "w")?, Value::Double(0.5));
    assert_eq!(g.get_property(Kind::Node, second, "ok")?, Value::Bool(true));
    assert_eq!(
        g.get_property(Kind::Node, second, "s")?,
        Value::String("text".into())
    );

    let mut refused = Batch::new()?;
    refused
        .remove_edge(edge)?
        .remove_node(first)?
        .remove_node(9999)?;
    let error = g.apply(&refused).unwrap_err();
    assert_eq!(error.status, Status::NotFound);
    assert_eq!(error.batch_index, Some(2));
    assert!(error.to_string().contains("batch operation 2"), "{error}");
    assert_eq!((g.node_count(), g.edge_count()), (2, 1));

    let mut removal = Batch::new()?;
    removal.remove_edge(edge)?.remove_node(first)?;
    g.apply(&removal)?;
    assert_eq!((g.node_count(), g.edge_count()), (1, 0));
    Ok(())
}

#[test]
fn compaction_keeps_every_answer() -> Outcome {
    let mut g = Graph::new()?;
    let nodes = chain(&mut g, 20)?;
    g.remove_node(nodes[0])?;
    assert!(g.compaction_debt()? >= 0.0);
    g.compact()?;
    g.add_node(1)?;
    assert_eq!(g.node_count(), 20);
    assert_eq!(
        g.traverse(nodes[1], &Walk::default())?.collect::<Vec<_>>(),
        nodes[1..]
    );
    Ok(())
}

#[test]
fn save_and_load_round_trip_and_a_damaged_file_is_refused() -> Outcome {
    let scratch = Scratch::new("persistence")?;
    let path = scratch.file("saved.bin");
    let mut g = Graph::new()?;
    let nodes = chain(&mut g, 5)?;
    g.set_property(Kind::Node, nodes[0], "label", "alpha")?;
    assert_eq!(g.save(&path)?, fs::metadata(&path)?.len());

    let mut loaded = Graph::load(&path)?;
    assert_eq!((loaded.node_count(), loaded.edge_count()), (5, 4));
    assert_eq!(
        loaded.get_property(Kind::Node, nodes[0], "label")?,
        Value::String("alpha".into())
    );
    assert_eq!(
        loaded
            .traverse(nodes[0], &Walk::default())?
            .collect::<Vec<_>>(),
        nodes
    );
    assert_eq!(loaded.add_node(1)?, nodes[4] + 1);
    drop(loaded);

    let half = fs::metadata(&path)?.len() / 2;
    fs::OpenOptions::new()
        .write(true)
        .open(&path)?
        .set_len(half)?;
    let error = Graph::load(&path).unwrap_err();
    assert_eq!(error.status, Status::Corrupt);
    assert!(error.offset.is_some());
    assert!(error.to_string().contains("byte offset"), "{error}");
    assert_eq!(
        Graph::load(scratch.file("absent.bin")).unwrap_err().status,
        Status::Io
    );
    Ok(())
}

#[test]
fn dropped_handles_release_their_memory() -> Outcome {
    // Run under a leak checker this is the proof; here it proves drop is safe
    // in every order, including a snapshot and a cursor outliving their graph.
    for _ in 0..200 {
        let mut g = Graph::new()?;
        let nodes = chain(&mut g, 8)?;
        let snapshot = g.snapshot()?;
        let cursor = g.nodes()?;
        let traversal = g.traverse(nodes[0], &Walk::default())?;
        drop(g);
        assert_eq!(cursor.count(), 8);
        assert_eq!(traversal.count(), 8);
        assert_eq!(snapshot.node_count(), 8);
    }
    Ok(())
}

#[test]
fn a_scratch_directory_is_never_adopted_from_someone_else() -> Outcome {
    let outer = Scratch::new("outer")?;
    let taken = outer
        .path()
        .join(format!("graph-lite-rs-{}-taken-0", std::process::id()));
    fs::create_dir(&taken)?;
    let theirs = taken.join("theirs.txt");
    fs::write(&theirs, "not ours")?;

    let ours = Scratch::new_in(outer.path(), "taken")?;
    assert_ne!(ours.path(), taken);
    fs::write(ours.file("ours.txt"), "ours")?;
    let ours_path = ours.path().to_path_buf();
    drop(ours);
    assert!(!ours_path.exists());
    assert_eq!(fs::read_to_string(&theirs)?, "not ours");
    Ok(())
}
