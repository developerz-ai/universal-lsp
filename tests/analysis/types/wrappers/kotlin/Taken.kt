// What the standard library hands on, by every type and every entry of the plugin's table.
import java.util.concurrent.ConcurrentHashMap

// row: Array
fun t1(x: Array<Row>) { for (r in x) { r.grade() } }
fun t2(x: List<Row>) { for (r in x) { r.grade() } }
fun t3(x: MutableList<Row>) { for (r in x) { r.grade() } }
fun t4(x: ArrayList<Row>) { for (r in x) { r.grade() } }
fun t5(x: Collection<Row>) { for (r in x) { r.grade() } }
fun t6(x: MutableCollection<Row>) { for (r in x) { r.grade() } }
fun t7(x: Iterable<Row>) { for (r in x) { r.grade() } }
fun t8(x: Set<Row>) { for (r in x) { r.grade() } }
fun t9(x: MutableSet<Row>) { for (r in x) { r.grade() } }
fun t10(x: LinkedHashSet<Row>) { for (r in x) { r.grade() } }
fun t11(x: HashSet<Row>) { for (r in x) { r.grade() } }
fun t12(x: ArrayDeque<Row>) { for (r in x) { r.grade() } }
fun t13(x: Sequence<Row>) { for (r in x) { r.grade() } }
fun t14(x: List<Row>) { x[0].grade() }
fun t15(x: List<Row>) { x.first().grade() }
fun t16(x: List<Row>) { x.last().grade() }
fun t17(x: List<Row>) { x.single().grade() }
fun t18(x: List<Row>) { x.get(0).grade() }
fun t19(x: List<Row>) { x.random().grade() }
fun t20(x: List<Row>) { x.elementAt(0).grade() }
fun t21(x: List<Row>) { x.maxBy { 1 }.grade() }
fun t22(x: List<Row>) { x.minBy { 1 }.grade() }
fun t23(x: MutableList<Row>) { x.removeAt(0).grade() }
fun t24(x: MutableList<Row>) { x.removeFirst().grade() }
fun t25(x: MutableList<Row>) { x.removeLast().grade() }
fun t26(x: List<Row>) { x.firstOrNull()?.grade() }
fun t27(x: List<Row>) { x.lastOrNull()?.grade() }
fun t28(x: List<Row>) { x.singleOrNull()?.grade() }
fun t29(x: List<Row>) { x.find { true }?.grade() }
fun t30(x: List<Row>) { x.findLast { true }?.grade() }
fun t31(x: List<Row>) { x.getOrNull(0)?.grade() }
fun t32(x: List<Row>) { x.randomOrNull()?.grade() }
fun t33(x: List<Row>) { x.elementAtOrNull(0)?.grade() }
fun t34(x: List<Row>) { x.maxByOrNull { 1 }?.grade() }
fun t35(x: List<Row>) { x.minByOrNull { 1 }?.grade() }
fun t36(x: List<Row>) { x.filter { true }.first().grade() }
fun t37(x: List<Row>) { x.filterNot { true }.first().grade() }
fun t38(x: List<Row>) { x.sortedBy { 1 }.first().grade() }
fun t39(x: List<Row>) { x.sortedByDescending { 1 }.first().grade() }
fun t40(x: List<Row>) { x.sortedWith { _, _ -> 1 }.first().grade() }
fun t41(x: List<Row>) { x.reversed().first().grade() }
fun t42(x: List<Row>) { x.toList().first().grade() }
fun t43(x: List<Row>) { x.toMutableList().first().grade() }
fun t44(x: List<Row>) { x.toSet().first().grade() }
fun t45(x: List<Row>) { x.take(1).first().grade() }
fun t46(x: List<Row>) { x.takeLast(1).first().grade() }
fun t47(x: List<Row>) { x.takeWhile { true }.first().grade() }
fun t48(x: List<Row>) { x.drop(1).first().grade() }
fun t49(x: List<Row>) { x.dropLast(1).first().grade() }
fun t50(x: List<Row>) { x.dropWhile { true }.first().grade() }
fun t51(x: List<Row>) { x.distinct().first().grade() }
fun t52(x: List<Row>) { x.distinctBy { 1 }.first().grade() }
fun t53(x: List<Row>) { x.asSequence().first().grade() }
fun t54(x: List<Row>) { x.asIterable().first().grade() }
fun t55(x: List<Row>) { x.shuffled().first().grade() }
fun t56(x: List<Row>) { x.subList(0, 1).first().grade() }
fun t57(x: List<Row>) { x.onEach { }.first().grade() }
fun t58(x: List<Row>) { x.forEach { r -> r.grade() } }
fun t59(x: List<Row>) { x.map { r -> r.grade() } }
fun t60(x: List<Row>) { x.filter { r -> r.grade() > 1 } }
fun t61(x: List<Row>) { x.filterNot { r -> r.grade() > 1 } }
fun t62(x: List<Row>) { x.flatMap { r -> listOf(r.grade()) } }
fun t63(x: List<Row>) { x.mapNotNull { r -> r.grade() } }
fun t64(x: List<Row>) { x.any { r -> r.grade() > 1 } }
fun t65(x: List<Row>) { x.all { r -> r.grade() > 1 } }
fun t66(x: List<Row>) { x.none { r -> r.grade() > 1 } }
fun t67(x: List<Row>) { x.count { r -> r.grade() > 1 } }
fun t68(x: List<Row>) { x.first { r -> r.grade() > 1 } }
fun t69(x: List<Row>) { x.firstOrNull { r -> r.grade() > 1 } }
fun t70(x: List<Row>) { x.last { r -> r.grade() > 1 } }
fun t71(x: List<Row>) { x.lastOrNull { r -> r.grade() > 1 } }
fun t72(x: List<Row>) { x.single { r -> r.grade() > 1 } }
fun t73(x: List<Row>) { x.singleOrNull { r -> r.grade() > 1 } }
fun t74(x: List<Row>) { x.find { r -> r.grade() > 1 } }
fun t75(x: List<Row>) { x.findLast { r -> r.grade() > 1 } }
fun t76(x: List<Row>) { x.sortedBy { r -> r.grade() } }
fun t77(x: List<Row>) { x.sortedByDescending { r -> r.grade() } }
fun t78(x: List<Row>) { x.sumOf { r -> r.grade() } }
fun t79(x: List<Row>) { x.maxOf { r -> r.grade() } }
fun t80(x: List<Row>) { x.minOf { r -> r.grade() } }
fun t81(x: List<Row>) { x.maxByOrNull { r -> r.grade() } }
fun t82(x: List<Row>) { x.minByOrNull { r -> r.grade() } }
fun t83(x: List<Row>) { x.groupBy { r -> r.grade() } }
fun t84(x: List<Row>) { x.associateBy { r -> r.grade() } }
fun t85(x: List<Row>) { x.associateWith { r -> r.grade() } }
fun t86(x: List<Row>) { x.partition { r -> r.grade() > 1 } }
fun t87(x: List<Row>) { x.takeWhile { r -> r.grade() > 1 } }
fun t88(x: List<Row>) { x.dropWhile { r -> r.grade() > 1 } }
fun t89(x: List<Row>) { x.distinctBy { r -> r.grade() } }
fun t90(x: List<Row>) { x.indexOfFirst { r -> r.grade() > 1 } }
fun t91(x: List<Row>) { x.indexOfLast { r -> r.grade() > 1 } }
fun t92(x: List<Row>) { x.onEach { r -> r.grade() } }
fun t93(x: List<Row>) { x.associate { r -> r.grade() to 1 } }
fun t94(x: MutableList<Row>) { x.removeAll { r -> r.grade() > 1 } }
fun t107(x: List<Row>) { x.groupBy({ 1 }, { r -> r.grade() }) }
fun t108(x: List<Row>) { x.associateBy({ 1 }) { r -> r.grade() } }
// row: Map
fun t95(x: Map<String, Row>) { x["k"]?.grade() }
fun t96(x: MutableMap<String, Row>) { x["k"]?.grade() }
fun t97(x: HashMap<String, Row>) { x["k"]?.grade() }
fun t98(x: LinkedHashMap<String, Row>) { x["k"]?.grade() }
fun t99(x: ConcurrentHashMap<String, Row>) { x["k"]?.grade() }
fun t100(x: Map<String, Row>) { x.get("k")?.grade() }
fun t101(x: Map<String, Row>) { x.getValue("k").grade() }
fun t102(x: MutableMap<String, Row>) { x.getOrPut("k") { Row() }.grade() }
fun t103(x: Map<String, Row>) { x.getOrElse("k") { Row() }.grade() }
fun t104(x: Map<String, Row>) { x.getOrDefault("k", Row()).grade() }
fun t105(x: Map<String, Row>) { x.values.first().grade() }
// row: Lazy
fun t106(x: Lazy<Row>) { x.value.grade() }
