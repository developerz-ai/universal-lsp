// What crates hand on. Not compiled anywhere, but read in their sources: anyhow 1.0.105, futures
// 0.3.34, once_cell 1.21.4, tokio 1.55.0, lock_api 0.4 (parking_lot's locks) and Axum 0.8.4,
// whose extractors are each `pub struct Json<T>(pub T)` with `Deref<Target = T>`. All but `Path`
// are `Clone`.
use std::sync::Arc;

use anyhow::Context;
use axum::extract::{Extension, Form, Json, Path, Query, State};
use futures::future::{BoxFuture, LocalBoxFuture};
use once_cell::sync::Lazy;
use tokio::sync::{Mutex, RwLock};
use tokio::task::JoinHandle;

use crate::row::Row;

// row: Option
async fn t1(x: Option<Row>) { x.context("row").unwrap().grade(); }
async fn t2(x: Option<Row>) { x.with_context(|| "row").unwrap().grade(); }
// row: Result
async fn t3(x: Result<Row, u8>) { x.context("row").unwrap().grade(); }
async fn t4(x: Result<Row, u8>) { x.with_context(|| "row").unwrap().grade(); }
// row: Future
async fn t5(x: BoxFuture<'static, Row>) { x.await.grade(); }
async fn t6(x: LocalBoxFuture<'static, Row>) { x.await.grade(); }
// row: JoinHandle
async fn t7(x: JoinHandle<Row>) { x.await.unwrap().grade(); }
async fn t8(x: std::thread::JoinHandle<Row>) { x.join().unwrap().grade(); }
// row: Arc
async fn t9(x: Lazy<Row>) { x.grade(); }
// row: Mutex
async fn t10(x: Mutex<Row>) { x.lock().await.grade(); }
async fn t11(x: Mutex<Row>) { x.blocking_lock().grade(); }
async fn t12(x: Arc<Mutex<Row>>) { x.lock_owned().await.grade(); }
async fn t13(x: Arc<RwLock<Row>>) { x.read_owned().await.grade(); }
async fn t14(x: Arc<RwLock<Row>>) { x.write_owned().await.grade(); }
// row: MutexGuard
async fn t15(x: Mutex<Row>) { x.lock().await.grade(); }
async fn t16(x: parking_lot::Mutex<Row>) { if let Some(r) = x.try_lock() { r.grade(); } }
// row: State
async fn t17(State(r): State<Row>) { r.grade(); }
async fn t18(x: State<Row>) { x.0.grade(); }
async fn t19(x: State<Row>) { x.clone().grade(); }
async fn t20(Json(r): Json<Row>) { r.grade(); }
async fn t21(x: Json<Row>) { x.0.grade(); }
async fn t22(x: Json<Row>) { x.clone().grade(); }
async fn t23(Extension(r): Extension<Row>) { r.grade(); }
async fn t24(x: Extension<Row>) { x.0.grade(); }
async fn t25(x: Extension<Row>) { x.clone().grade(); }
async fn t26(Form(r): Form<Row>) { r.grade(); }
async fn t27(x: Form<Row>) { x.0.grade(); }
async fn t28(x: Form<Row>) { x.clone().grade(); }
// row: Path
async fn t29(Path(r): Path<Row>) { r.grade(); }
async fn t30(x: Path<Row>) { x.0.grade(); }
async fn t31(x: Path<Row>) { x.clone().grade(); }
// row: Query
async fn t32(Query(r): Query<Row>) { r.grade(); }
async fn t33(x: Query<Row>) { x.0.grade(); }
