// What the standard library hands on, by every type and every entry of the plugin's table.
use std::borrow::Cow;
use std::cell::{LazyCell, OnceCell, Ref, RefCell, RefMut};
use std::cmp::Ordering;
use std::collections::{BTreeMap, BTreeSet, BinaryHeap, HashMap, HashSet, LinkedList, VecDeque};
use std::future::Future;
use std::mem::ManuallyDrop;
use std::ops::{Deref, DerefMut};
use std::pin::Pin;
use std::rc::Rc;
use std::sync::{Arc, LazyLock, Mutex, MutexGuard, OnceLock, PoisonError, RwLock, RwLockReadGuard, RwLockWriteGuard, Weak};

use crate::row::{row, Row, Small};

// row: Option
fn t1(x: Option<Row>) { x.unwrap().grade(); }
fn t2(x: Option<Row>) { x.expect("row").grade(); }
fn t3(x: Option<Row>) { x.unwrap_or(row()).grade(); }
fn t4(x: Option<Row>) { x.unwrap_or_default().grade(); }
fn t5(x: Option<Row>) { x.unwrap_or_else(row).grade(); }
fn t6(mut x: Option<Row>) { x.insert(row()).grade(); }
fn t7(mut x: Option<Row>) { x.get_or_insert(row()).grade(); }
fn t8(mut x: Option<Row>) { x.get_or_insert_with(row).grade(); }
fn t9(x: Option<Row>) -> Option<u32> { Some(x?.grade()) }
fn t10(x: Option<Row>) { for r in x { r.grade(); } }
fn t11(x: Option<Row>) { if let Some(r) = x { r.grade(); } }
fn t12(x: Option<Row>) { x.as_ref().unwrap().grade(); }
fn t13(x: Option<&Row>) { x.cloned().unwrap().grade(); }
fn t14(x: Option<&Small>) { x.copied().unwrap().grade(); }
fn t15(x: Option<Row>) { x.clone().unwrap().grade(); }
fn t16(x: Option<Row>) { x.filter(|_| true).unwrap().grade(); }
fn t17(x: Option<Row>) { x.or(None).unwrap().grade(); }
fn t18(x: Option<Row>) { x.or_else(|| None).unwrap().grade(); }
fn t19(x: Option<Row>) { x.xor(None).unwrap().grade(); }
fn t20(x: Option<Row>) { x.inspect(|_| ()).unwrap().grade(); }
fn t21(mut x: Option<Row>) { x.as_mut().unwrap().grade(); }
fn t22(mut x: Option<Row>) { x.take().unwrap().grade(); }
fn t23(mut x: Option<Row>) { x.replace(row()).unwrap().grade(); }
fn t24(x: Option<Box<Row>>) { x.as_deref().unwrap().grade(); }
fn t25(mut x: Option<Box<Row>>) { x.as_deref_mut().unwrap().grade(); }
fn t26(x: Option<Row>) { x.ok_or(1).unwrap().grade(); }
fn t27(x: Option<Row>) { x.ok_or_else(|| 1).unwrap().grade(); }
fn t28(x: Option<Row>) { x.iter().next().unwrap().grade(); }
fn t29(x: Option<Row>) { x.into_iter().next().unwrap().grade(); }
fn t30(mut x: Option<Row>) { x.iter_mut().next().unwrap().grade(); }
fn t31(x: Option<Row>) { x.map(|r| r.grade()); }
fn t32(x: Option<Row>) { x.and_then(|r| Some(r.grade())); }
fn t33(x: Option<Row>) { x.is_some_and(|r| r.grade() > 1); }
fn t34(x: Option<Row>) { x.is_none_or(|r| r.grade() > 1); }
fn t35(x: Option<Row>) { x.map_or(0, |r| r.grade()); }
fn t36(x: Option<Row>) { x.map_or_else(|| 0, |r| r.grade()); }
fn t37(x: Option<Row>) { x.filter(|r| r.grade() > 1); }
fn t38(x: Option<Row>) { x.inspect(|r| drop(r.grade())); }
// row: Result
fn t39(x: Result<Row, u8>) { x.unwrap().grade(); }
fn t40(x: Result<Row, u8>) { x.expect("row").grade(); }
fn t41(x: Result<Row, u8>) { x.unwrap_or(row()).grade(); }
fn t42(x: Result<Row, u8>) { x.unwrap_or_default().grade(); }
fn t43(x: Result<Row, u8>) { x.unwrap_or_else(|_| row()).grade(); }
fn t44(x: Result<Row, u8>) { x.as_ref().unwrap().grade(); }
fn t45(x: Result<Row, u8>) { x.clone().unwrap().grade(); }
fn t46(x: Result<Row, u8>) { x.map_err(|_| 1).unwrap().grade(); }
fn t47(x: Result<Row, u8>) { x.or_else(|_| Err(1)).unwrap().grade(); }
fn t48(x: Result<Row, u8>) { x.inspect(|_| ()).unwrap().grade(); }
fn t49(x: Result<Row, u8>) { x.inspect_err(|_| ()).unwrap().grade(); }
fn t50(x: Result<Row, u8>) { x.ok().unwrap().grade(); }
fn t51(mut x: Result<Row, u8>) { x.as_mut().unwrap().grade(); }
fn t52(x: Result<&Row, u8>) { x.cloned().unwrap().grade(); }
fn t53(x: Result<&Small, u8>) { x.copied().unwrap().grade(); }
fn t54(x: Result<Box<Row>, u8>) { x.as_deref().unwrap().grade(); }
fn t55(mut x: Result<Box<Row>, u8>) { x.as_deref_mut().unwrap().grade(); }
fn t56(x: Result<Row, u8>) -> Result<u32, u8> { Ok(x?.grade()) }
fn t57(x: Result<Row, u8>) { for r in x { r.grade(); } }
fn t58(x: Result<Row, u8>) { if let Ok(r) = x { r.grade(); } }
fn t59(x: Result<Row, u8>) { x.map(|r| r.grade()); }
fn t60(x: Result<Row, u8>) { x.and_then(|r| Ok(r.grade())); }
fn t61(x: Result<Row, u8>) { x.is_ok_and(|r| r.grade() > 1); }
fn t62(x: Result<Row, u8>) { x.map_or(0, |r| r.grade()); }
fn t63(x: Result<Row, u8>) { x.inspect(|r| drop(r.grade())); }
// row: Future
async fn t64(x: impl Future<Output = Row>) { x.await.grade(); }
// row: HashSet
fn t65(x: HashSet<Row>) { for r in x { r.grade(); } }
fn t66(x: BTreeSet<Row>) { for r in x { r.grade(); } }
fn t67(x: BinaryHeap<Row>) { for r in x { r.grade(); } }
fn t68(x: VecDeque<Row>) { for r in x { r.grade(); } }
fn t69(x: LinkedList<Row>) { for r in x { r.grade(); } }
fn t70(x: BTreeSet<Row>) { x.first().unwrap().grade(); }
fn t71(x: BTreeSet<Row>) { x.last().unwrap().grade(); }
fn t72(x: HashSet<Row>) { x.get(&row()).unwrap().grade(); }
fn t73(x: BinaryHeap<Row>) { x.peek().unwrap().grade(); }
fn t74(x: VecDeque<Row>) { x.front().unwrap().grade(); }
fn t75(x: VecDeque<Row>) { x.back().unwrap().grade(); }
fn t76(mut x: HashSet<Row>) { x.take(&row()).unwrap().grade(); }
fn t77(mut x: BinaryHeap<Row>) { x.pop().unwrap().grade(); }
fn t78(mut x: BTreeSet<Row>) { x.pop_first().unwrap().grade(); }
fn t79(mut x: BTreeSet<Row>) { x.pop_last().unwrap().grade(); }
fn t80(mut x: VecDeque<Row>) { x.pop_front().unwrap().grade(); }
fn t81(mut x: VecDeque<Row>) { x.pop_back().unwrap().grade(); }
fn t82(mut x: VecDeque<Row>) { x.front_mut().unwrap().grade(); }
fn t83(mut x: VecDeque<Row>) { x.back_mut().unwrap().grade(); }
fn t84(x: HashSet<Row>) { x.iter().next().unwrap().grade(); }
fn t85(x: HashSet<Row>) { x.into_iter().next().unwrap().grade(); }
fn t86(x: HashSet<Row>) { x.clone().iter().next().unwrap().grade(); }
fn t87(mut x: VecDeque<Row>) { x.iter_mut().next().unwrap().grade(); }
fn t88(mut x: HashSet<Row>) { x.drain().next().unwrap().grade(); }
fn t89(mut x: HashSet<Row>) { x.retain(|r| r.grade() > 1); }
// row: Vec
fn t90(x: Vec<Row>) { x[0].grade(); }
fn t91(x: &[Row]) { x[0].grade(); }
fn t92(x: &[Row]) { for r in x { r.grade(); } }
fn t93(mut x: Vec<Row>) { x.swap_remove(0).grade(); }
fn t94(mut x: Vec<Row>) { x.remove(0).grade(); }
fn t95(mut x: Vec<Row>) { x.split_off(1)[0].grade(); }
fn t96(mut x: Vec<Row>) { x.as_mut_slice()[0].grade(); }
fn t97(mut x: Vec<Row>) { x.first_mut().unwrap().grade(); }
fn t98(mut x: Vec<Row>) { x.last_mut().unwrap().grade(); }
fn t99(mut x: Vec<Row>) { x.get_mut(0).unwrap().grade(); }
fn t100(mut x: Vec<Row>) { x.pop().unwrap().grade(); }
fn t101(mut x: Vec<Row>) { x.iter_mut().next().unwrap().grade(); }
fn t102(mut x: Vec<Row>) { x.drain(..).next().unwrap().grade(); }
fn t103(x: Vec<Row>) { x.clone()[0].grade(); }
fn t104(x: Vec<Row>) { x.to_vec()[0].grade(); }
fn t105(x: Vec<Row>) { x.as_slice()[0].grade(); }
fn t106(x: Vec<Row>) { x.first().unwrap().grade(); }
fn t107(x: Vec<Row>) { x.last().unwrap().grade(); }
fn t108(x: Vec<Row>) { x.get(0).unwrap().grade(); }
fn t109(x: Vec<Row>) { x.iter().next().unwrap().grade(); }
fn t110(x: Vec<Row>) { x.into_iter().next().unwrap().grade(); }
fn t111(mut x: Vec<Row>) { x.retain(|r| r.grade() > 1); }
fn t112(mut x: Vec<Row>) { x.retain_mut(|r| r.grade() > 1); }
fn t113(mut x: Vec<Row>) { x.sort_by_key(|r| r.grade()); }
fn t114(mut x: Vec<Row>) { x.sort_unstable_by_key(|r| r.grade()); }
fn t115(mut x: Vec<Row>) { x.sort_by_cached_key(|r| r.grade()); }
// row: Iterator
fn t116(x: impl IntoIterator<Item = Row>) { for r in x { r.grade(); } }
fn t117(mut x: impl DoubleEndedIterator<Item = Row>) { x.next().unwrap().grade(); }
fn t118(mut x: impl ExactSizeIterator<Item = Row>) { x.next().unwrap().grade(); }
fn t119(x: impl Iterator<Item = Row>) { x.into_iter().next().unwrap().grade(); }
fn t120(x: impl Iterator<Item = Row>) { x.filter(|_| true).next().unwrap().grade(); }
fn t121(x: impl Iterator<Item = Row>) { x.skip(1).next().unwrap().grade(); }
fn t122(x: impl Iterator<Item = Row>) { x.take(1).next().unwrap().grade(); }
fn t123(x: impl Iterator<Item = Row>) { x.step_by(1).next().unwrap().grade(); }
fn t124(x: impl Iterator<Item = Row>) { x.skip_while(|_| true).next().unwrap().grade(); }
fn t125(x: impl Iterator<Item = Row>) { x.take_while(|_| true).next().unwrap().grade(); }
fn t126(x: impl Iterator<Item = Row>) { x.inspect(|_| ()).next().unwrap().grade(); }
fn t127(x: impl Iterator<Item = Row>) { x.fuse().next().unwrap().grade(); }
fn t128(x: impl Iterator<Item = Row>) { x.chain(None).next().unwrap().grade(); }
fn t129(x: impl Iterator<Item = Row>) { x.peekable().next().unwrap().grade(); }
fn t130(mut x: impl Iterator<Item = Row>) { x.by_ref().next().unwrap().grade(); }
fn t131(x: Vec<Row>) { x.iter().rev().next().unwrap().grade(); }
fn t132(x: Vec<Row>) { x.iter().cloned().next().unwrap().grade(); }
fn t133(x: Vec<Row>) { x.iter().cycle().next().unwrap().grade(); }
fn t134(x: Vec<Row>) { x.iter().clone().next().unwrap().grade(); }
fn t135(x: Vec<Small>) { x.iter().copied().next().unwrap().grade(); }
fn t136(x: impl Iterator<Item = Row>) { x.last().unwrap().grade(); }
fn t137(x: impl Iterator<Item = Row>) { x.max_by_key(|_| 1).unwrap().grade(); }
fn t138(x: impl Iterator<Item = Row>) { x.min_by_key(|_| 1).unwrap().grade(); }
fn t139(x: impl Iterator<Item = Row>) { x.max_by(|_, _| Ordering::Less).unwrap().grade(); }
fn t140(x: impl Iterator<Item = Row>) { x.min_by(|_, _| Ordering::Less).unwrap().grade(); }
fn t141(x: impl Iterator<Item = Row>) { x.max().unwrap().grade(); }
fn t142(x: impl Iterator<Item = Row>) { x.min().unwrap().grade(); }
fn t143(x: impl Iterator<Item = Row>) { x.reduce(|a, _| a).unwrap().grade(); }
fn t144(mut x: impl Iterator<Item = Row>) { x.nth(0).unwrap().grade(); }
fn t145(mut x: impl Iterator<Item = Row>) { x.find(|_| true).unwrap().grade(); }
fn t146(mut x: impl DoubleEndedIterator<Item = Row>) { x.next_back().unwrap().grade(); }
fn t147(mut x: impl DoubleEndedIterator<Item = Row>) { x.nth_back(0).unwrap().grade(); }
fn t148(x: impl Iterator<Item = Row>) { x.peekable().peek().unwrap().grade(); }
fn t149(x: impl Iterator<Item = Row>) { x.map(|r| r.grade()).count(); }
fn t150(x: impl Iterator<Item = Row>) { x.for_each(|r| drop(r.grade())); }
fn t151(x: impl Iterator<Item = Row>) { x.filter(|r| r.grade() > 1).count(); }
fn t152(x: impl Iterator<Item = Row>) { x.filter_map(|r| Some(r.grade())).count(); }
fn t153(x: impl Iterator<Item = Row>) { x.flat_map(|r| Some(r.grade())).count(); }
fn t154(x: impl Iterator<Item = Row>) { x.max_by_key(|r| r.grade()); }
fn t155(x: impl Iterator<Item = Row>) { x.min_by_key(|r| r.grade()); }
fn t156(x: impl Iterator<Item = Row>) { x.skip_while(|r| r.grade() > 1).count(); }
fn t157(x: impl Iterator<Item = Row>) { x.take_while(|r| r.grade() > 1).count(); }
fn t158(x: impl Iterator<Item = Row>) { x.map_while(|r| Some(r.grade())).count(); }
fn t159(x: impl Iterator<Item = Row>) { x.inspect(|r| drop(r.grade())).count(); }
fn t160(x: impl Iterator<Item = Row>) { let _: (Vec<Row>, Vec<Row>) = x.partition(|r| r.grade() > 1); }
fn t161(mut x: impl Iterator<Item = Row>) { x.find(|r| r.grade() > 1); }
fn t162(mut x: impl Iterator<Item = Row>) { x.any(|r| r.grade() > 1); }
fn t163(mut x: impl Iterator<Item = Row>) { x.all(|r| r.grade() > 1); }
fn t164(mut x: impl Iterator<Item = Row>) { x.position(|r| r.grade() > 1); }
fn t165(mut x: impl Iterator<Item = Row>) { x.find_map(|r| Some(r.grade())); }
fn t166(mut x: impl Iterator<Item = Row>) { let _ = x.try_for_each(|r| Some(drop(r.grade()))); }
fn t167(x: impl Iterator<Item = Row>) { for (_, r) in x.enumerate() { r.grade(); } }
// row: #pairs
fn t168(x: Vec<Row>) { for (_, r) in x.iter().enumerate().rev() { r.grade(); } }
fn t169(x: Vec<Row>) { for (_, r) in x.iter().enumerate().skip(1) { r.grade(); } }
fn t170(x: Vec<Row>) { for (_, r) in x.iter().enumerate().take(1) { r.grade(); } }
fn t171(x: Vec<Row>) { for (_, r) in x.iter().enumerate().filter(|_| true) { r.grade(); } }
fn t172(x: Vec<Row>) { for (_, r) in x.iter().enumerate().skip_while(|_| true) { r.grade(); } }
fn t173(x: Vec<Row>) { for (_, r) in x.iter().enumerate().take_while(|_| true) { r.grade(); } }
fn t174(x: Vec<Row>) { for (_, r) in x.iter().enumerate().step_by(1) { r.grade(); } }
// row: #pair
fn t175(x: Vec<Row>) { for pair in x.iter().enumerate() { pair.1.grade(); } }
fn t176(x: Vec<Row>) { for (_, r) in x.iter().enumerate() { r.grade(); } }
// row: HashMap
fn t177(x: HashMap<u8, Row>) { for (_, r) in x { r.grade(); } }
fn t178(x: BTreeMap<u8, Row>) { for (_, r) in x { r.grade(); } }
fn t179(x: HashMap<u8, Row>) { x.get(&1).unwrap().grade(); }
fn t180(x: HashMap<u8, Row>) { x.values().next().unwrap().grade(); }
fn t181(x: HashMap<u8, Row>) { x.into_values().next().unwrap().grade(); }
fn t182(x: HashMap<u8, Row>) { x.clone().get(&1).unwrap().grade(); }
fn t183(mut x: HashMap<u8, Row>) { x.get_mut(&1).unwrap().grade(); }
fn t184(mut x: HashMap<u8, Row>) { x.remove(&1).unwrap().grade(); }
fn t185(mut x: HashMap<u8, Row>) { x.insert(1, row()).unwrap().grade(); }
fn t186(mut x: HashMap<u8, Row>) { x.values_mut().next().unwrap().grade(); }
fn t187(x: HashMap<u8, Row>) { x[&1].grade(); }
fn t188(x: HashMap<u8, Row>) { for (_, r) in x.iter() { r.grade(); } }
fn t189(x: HashMap<u8, Row>) { for (_, r) in x.into_iter() { r.grade(); } }
fn t190(mut x: HashMap<u8, Row>) { for (_, r) in x.iter_mut() { r.grade(); } }
fn t191(mut x: HashMap<u8, Row>) { for (_, r) in x.drain() { r.grade(); } }
// row: Arc
fn t192(x: Arc<Row>) { x.grade(); }
fn t193(x: Rc<Row>) { x.grade(); }
fn t194(x: Box<Row>) { x.grade(); }
fn t195(x: Cow<'_, Row>) { x.grade(); }
fn t196(x: ManuallyDrop<Row>) { x.grade(); }
fn t197(x: LazyLock<Row>) { x.grade(); }
fn t198(x: LazyCell<Row>) { x.grade(); }
fn t199(x: Pin<Box<Row>>) { x.grade(); }
fn t200(x: Arc<Row>) { x.as_ref().grade(); }
fn t201(x: Arc<Row>) { x.deref().grade(); }
fn t202(x: Arc<Row>) { x.clone().grade(); }
fn t203(mut x: Box<Row>) { x.as_mut().grade(); }
fn t204(mut x: Box<Row>) { x.deref_mut().grade(); }
fn t205(x: Cow<'_, Row>) { x.into_owned().grade(); }
fn t206() { let x = Arc::new(row()); x.grade(); }
fn t207(a: Arc<Row>) { let x = Arc::clone(&a); x.grade(); }
// row: Weak
fn t208(x: Weak<Row>) { x.clone().upgrade().unwrap().grade(); }
fn t209(x: Weak<Row>) { x.upgrade().unwrap().clone().grade(); }
// row: #upgraded
fn t210(x: Weak<Row>) { x.upgrade().unwrap().grade(); }
fn t211(x: Weak<Row>) { x.upgrade().expect("row").grade(); }
fn t212(x: Weak<Row>) { if let Some(r) = x.upgrade() { r.grade(); } }
fn t213(x: Weak<Row>) -> Option<u32> { Some(x.upgrade()?.grade()) }
// row: Mutex
fn t214(x: Mutex<Row>) { x.lock().unwrap().grade(); }
fn t215(x: Mutex<Row>) { x.try_lock().unwrap().grade(); }
fn t216(x: RwLock<Row>) { x.read().unwrap().grade(); }
fn t217(x: RwLock<Row>) { x.write().unwrap().grade(); }
fn t218() { let x = Mutex::new(row()); x.lock().unwrap().grade(); }
// row: MutexGuard
fn t219(x: MutexGuard<'_, Row>) { x.grade(); }
fn t220(x: RwLockReadGuard<'_, Row>) { x.grade(); }
fn t221(x: RwLockWriteGuard<'_, Row>) { x.grade(); }
fn t222(x: Ref<'_, Row>) { x.grade(); }
fn t223(x: RefMut<'_, Row>) { x.grade(); }
fn t224(x: Mutex<Row>) { x.lock().unwrap().grade(); }
fn t225(x: Mutex<Row>) { x.lock().expect("lock").grade(); }
fn t226(x: Mutex<Row>) { if let Ok(r) = x.lock() { r.grade(); } }
fn t227<'a>(x: &'a Mutex<Row>) -> Result<u32, PoisonError<MutexGuard<'a, Row>>> { Ok(x.lock()?.grade()) }
// row: RefCell
fn t228(x: RefCell<Row>) { x.borrow().grade(); }
fn t229(x: RefCell<Row>) { x.borrow_mut().grade(); }
fn t230() { let x = RefCell::new(row()); x.borrow().grade(); }
// row: OnceLock
fn t231(x: OnceLock<Row>) { x.get_or_init(row).grade(); }
fn t232(x: OnceCell<Row>) { x.get_or_init(row).grade(); }
fn t233(x: OnceLock<Row>) { x.get().unwrap().grade(); }
fn t234(mut x: OnceLock<Row>) { x.get_mut().unwrap().grade(); }
