import java.lang.ref.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.*;
import java.util.function.*;
import java.util.stream.*;

enum Side { LEFT }

// What the standard library hands on, by every type and every entry of the plugin's table.
class Taken {
  // row: Optional
  void t1(Optional<Row> x) throws Exception { x.get().grade(); }
  void t2(Optional<Row> x) throws Exception { x.orElse(null).grade(); }
  void t3(Optional<Row> x) throws Exception { x.orElseThrow().grade(); }
  void t4(Optional<Row> x) throws Exception { x.orElseGet(() -> null).grade(); }
  void t5(Optional<Row> x) throws Exception { x.filter(r -> true).get().grade(); }
  void t6(Optional<Row> x) throws Exception { x.or(() -> null).get().grade(); }
  void t7(Optional<Row> x) throws Exception { x.stream().toList().get(0).grade(); }
  void t8(Optional<Row> x) throws Exception { x.ifPresent(r -> r.grade()); }
  void t9(Optional<Row> x) throws Exception { x.ifPresentOrElse(r -> r.grade(), () -> {}); }
  void t10(Optional<Row> x) throws Exception { x.map(r -> r.grade()); }
  void t11(Optional<Row> x) throws Exception { x.flatMap(r -> Optional.of(r.grade())); }
  void t12(Optional<Row> x) throws Exception { x.filter(r -> r.grade() > 1); }
  // row: Collection
  void t13(Collection<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t14(Iterable<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t15(List<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t16(ArrayList<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t17(LinkedList<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t18(Vector<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t19(Stack<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t20(Set<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t21(HashSet<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t22(LinkedHashSet<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t23(TreeSet<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t24(SortedSet<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t25(NavigableSet<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t26(Queue<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t27(Deque<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t28(ArrayDeque<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t29(PriorityQueue<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t30(BlockingQueue<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t31(CopyOnWriteArrayList<Row> x) throws Exception { for (var r : x) { r.grade(); } }
  void t32(List<Row> x) throws Exception { x.get(0).grade(); }
  void t33(List<Row> x) throws Exception { x.getFirst().grade(); }
  void t34(List<Row> x) throws Exception { x.getLast().grade(); }
  void t35(SortedSet<Row> x) throws Exception { x.first().grade(); }
  void t36(SortedSet<Row> x) throws Exception { x.last().grade(); }
  void t37(Queue<Row> x) throws Exception { x.peek().grade(); }
  void t38(Deque<Row> x) throws Exception { x.peekFirst().grade(); }
  void t39(Deque<Row> x) throws Exception { x.peekLast().grade(); }
  void t40(Queue<Row> x) throws Exception { x.poll().grade(); }
  void t41(Deque<Row> x) throws Exception { x.pollFirst().grade(); }
  void t42(Deque<Row> x) throws Exception { x.pollLast().grade(); }
  void t43(Deque<Row> x) throws Exception { x.pop().grade(); }
  void t44(Queue<Row> x) throws Exception { x.element().grade(); }
  void t45(Deque<Row> x) throws Exception { x.removeFirst().grade(); }
  void t46(Deque<Row> x) throws Exception { x.removeLast().grade(); }
  void t47(BlockingQueue<Row> x) throws Exception { x.take().grade(); }
  void t48(List<Row> x) throws Exception { x.subList(0, 1).get(0).grade(); }
  void t49(List<Row> x) throws Exception { x.reversed().get(0).grade(); }
  void t50(List<Row> x) throws Exception { x.stream().findFirst().get().grade(); }
  void t51(List<Row> x) throws Exception { x.parallelStream().findFirst().get().grade(); }
  void t52(List<Row> x) throws Exception { x.iterator().next().grade(); }
  void t53(List<Row> x) throws Exception { x.listIterator().next().grade(); }
  void t54(Deque<Row> x) throws Exception { x.descendingIterator().next().grade(); }
  void t55(List<Row> x) throws Exception { x.forEach(r -> r.grade()); }
  void t56(List<Row> x) throws Exception { x.removeIf(r -> r.grade() > 1); }
  // row: []
  void t57(Row[] x) throws Exception { for (var r : x) { r.grade(); } }
  void t58(Row[] x) throws Exception { x[0].grade(); }
  // row: Stream
  void t59(Stream<Row> x) throws Exception { x.filter(r -> true).findFirst().get().grade(); }
  void t60(Stream<Row> x) throws Exception { x.sorted().findFirst().get().grade(); }
  void t61(Stream<Row> x) throws Exception { x.distinct().findFirst().get().grade(); }
  void t62(Stream<Row> x) throws Exception { x.limit(1).findFirst().get().grade(); }
  void t63(Stream<Row> x) throws Exception { x.skip(1).findFirst().get().grade(); }
  void t64(Stream<Row> x) throws Exception { x.peek(r -> {}).findFirst().get().grade(); }
  void t65(Stream<Row> x) throws Exception { x.takeWhile(r -> true).findFirst().get().grade(); }
  void t66(Stream<Row> x) throws Exception { x.dropWhile(r -> true).findFirst().get().grade(); }
  void t67(Stream<Row> x) throws Exception { x.parallel().findFirst().get().grade(); }
  void t68(Stream<Row> x) throws Exception { x.sequential().findFirst().get().grade(); }
  void t69(Stream<Row> x) throws Exception { x.onClose(null).findFirst().get().grade(); }
  void t70(Stream<Row> x) throws Exception { x.unordered().findFirst().get().grade(); }
  void t71(Stream<Row> x) throws Exception { x.findFirst().get().grade(); }
  void t72(Stream<Row> x) throws Exception { x.findAny().get().grade(); }
  void t73(Stream<Row> x) throws Exception { x.max(null).get().grade(); }
  void t74(Stream<Row> x) throws Exception { x.min(null).get().grade(); }
  void t75(Stream<Row> x) throws Exception { x.toList().get(0).grade(); }
  void t76(Stream<Row> x) throws Exception { x.iterator().next().grade(); }
  void t77(Stream<Row> x) throws Exception { x.map(r -> r.grade()); }
  void t78(Stream<Row> x) throws Exception { x.filter(r -> r.grade() > 1); }
  void t79(Stream<Row> x) throws Exception { x.flatMap(r -> Stream.of(r.grade())); }
  void t80(Stream<Row> x) throws Exception { x.forEach(r -> r.grade()); }
  void t81(Stream<Row> x) throws Exception { x.forEachOrdered(r -> r.grade()); }
  void t82(Stream<Row> x) throws Exception { x.anyMatch(r -> r.grade() > 1); }
  void t83(Stream<Row> x) throws Exception { x.allMatch(r -> r.grade() > 1); }
  void t84(Stream<Row> x) throws Exception { x.noneMatch(r -> r.grade() > 1); }
  void t85(Stream<Row> x) throws Exception { x.peek(r -> r.grade()); }
  void t86(Stream<Row> x) throws Exception { x.mapToInt(r -> r.grade()); }
  void t87(Stream<Row> x) throws Exception { x.mapToLong(r -> r.grade()); }
  void t88(Stream<Row> x) throws Exception { x.mapToDouble(r -> r.grade()); }
  void t89(Stream<Row> x) throws Exception { x.takeWhile(r -> r.grade() > 1); }
  void t90(Stream<Row> x) throws Exception { x.dropWhile(r -> r.grade() > 1); }
  // row: Iterator
  void t91(Iterator<Row> x) throws Exception { x.next().grade(); }
  void t92(ListIterator<Row> x) throws Exception { x.previous().grade(); }
  // row: Map
  void t93(Map<String, Row> x) throws Exception { x.get("k").grade(); }
  void t94(HashMap<String, Row> x) throws Exception { x.get("k").grade(); }
  void t95(LinkedHashMap<String, Row> x) throws Exception { x.get("k").grade(); }
  void t96(TreeMap<String, Row> x) throws Exception { x.get("k").grade(); }
  void t97(SortedMap<String, Row> x) throws Exception { x.get("k").grade(); }
  void t98(NavigableMap<String, Row> x) throws Exception { x.get("k").grade(); }
  void t99(ConcurrentMap<String, Row> x) throws Exception { x.get("k").grade(); }
  void t100(ConcurrentHashMap<String, Row> x) throws Exception { x.get("k").grade(); }
  void t101(EnumMap<Side, Row> x) throws Exception { x.get(Side.LEFT).grade(); }
  void t102(Map<String, Row> x) throws Exception { x.getOrDefault("k", null).grade(); }
  void t103(Map<String, Row> x) throws Exception { x.computeIfAbsent("k", k -> null).grade(); }
  void t104(Map<String, Row> x) throws Exception { x.putIfAbsent("k", null).grade(); }
  void t105(Map<String, Row> x) throws Exception { x.put("k", null).grade(); }
  void t106(Map<String, Row> x) throws Exception { x.values().iterator().next().grade(); }
  // row: Future
  void t107(Future<Row> x) throws Exception { x.get().grade(); }
  void t108(CompletableFuture<Row> x) throws Exception { x.join().grade(); }
  void t109(CompletableFuture<Row> x) throws Exception { x.getNow(null).grade(); }
  void t110(CompletionStage<Row> x) throws Exception { x.thenApply(r -> r.grade()); }
  void t111(CompletionStage<Row> x) throws Exception { x.thenAccept(r -> r.grade()); }
  void t112(CompletionStage<Row> x) throws Exception { x.thenCompose(r -> CompletableFuture.completedFuture(r.grade())); }
  void t113(CompletionStage<Row> x) throws Exception { x.thenApplyAsync(r -> r.grade()); }
  void t114(CompletionStage<Row> x) throws Exception { x.thenAcceptAsync(r -> r.grade()); }
  // row: Supplier
  void t115(Supplier<Row> x) throws Exception { x.get().grade(); }
  void t116(AtomicReference<Row> x) throws Exception { x.get().grade(); }
  void t117(ThreadLocal<Row> x) throws Exception { x.get().grade(); }
  void t118(WeakReference<Row> x) throws Exception { x.get().grade(); }
  void t119(SoftReference<Row> x) throws Exception { x.get().grade(); }
  // row: Callable
  void t120(Callable<Row> x) throws Exception { x.call().grade(); }
}
