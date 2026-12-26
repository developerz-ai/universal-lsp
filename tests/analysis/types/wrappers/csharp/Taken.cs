using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;

// What the standard library hands on, by every type and every entry of the plugin's table. No
// compiler has read it: there was none on the machine it was written on.
class Taken
{
    // row: Task
    async Task t1(Task<Row> x) { (await x).Grade(); }
    async Task t2(ValueTask<Row> x) { (await x).Grade(); }
    void t3(Task<Row> x) { x.Result.Grade(); }
    async Task t4(Task<Row> x) { (await x.ConfigureAwait(false)).Grade(); }
    // row: []
    void t5(Row[] x) { foreach (var r in x) { r.Grade(); } }
    void t6(List<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t7(IList<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t8(IReadOnlyList<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t9(ICollection<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t10(IReadOnlyCollection<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t11(Collection<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t12(ObservableCollection<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t13(IEnumerable<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t14(IOrderedEnumerable<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t15(IQueryable<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t16(HashSet<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t17(ISet<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t18(SortedSet<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t19(Queue<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t20(Stack<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t21(ConcurrentQueue<Row> x) { foreach (var r in x) { r.Grade(); } }
    void t22(ConcurrentBag<Row> x) { foreach (var r in x) { r.Grade(); } }
    async Task t23(IAsyncEnumerable<Row> x) { await foreach (var r in x) { r.Grade(); } }
    void t24(List<Row> x) { x[0].Grade(); }
    void t25(List<Row> x) { x.First().Grade(); }
    void t26(List<Row> x) { x.FirstOrDefault().Grade(); }
    void t27(List<Row> x) { x.Last().Grade(); }
    void t28(List<Row> x) { x.LastOrDefault().Grade(); }
    void t29(List<Row> x) { x.Single().Grade(); }
    void t30(List<Row> x) { x.SingleOrDefault().Grade(); }
    void t31(List<Row> x) { x.ElementAt(0).Grade(); }
    void t32(List<Row> x) { x.ElementAtOrDefault(0).Grade(); }
    void t33(List<Row> x) { x.Find(r => true).Grade(); }
    void t34(List<Row> x) { x.MaxBy(r => 1).Grade(); }
    void t35(List<Row> x) { x.MinBy(r => 1).Grade(); }
    void t36(Queue<Row> x) { x.Dequeue().Grade(); }
    void t37(Queue<Row> x) { x.Peek().Grade(); }
    void t38(Stack<Row> x) { x.Pop().Grade(); }
    void t39(List<Row> x) { x.Where(r => true).First().Grade(); }
    void t40(List<Row> x) { x.OrderBy(r => 1).First().Grade(); }
    void t41(List<Row> x) { x.OrderByDescending(r => 1).First().Grade(); }
    void t42(List<Row> x) { x.OrderBy(r => 1).ThenBy(r => 1).First().Grade(); }
    void t43(List<Row> x) { x.OrderBy(r => 1).ThenByDescending(r => 1).First().Grade(); }
    void t44(List<Row> x) { x.Take(1).First().Grade(); }
    void t45(List<Row> x) { x.Skip(1).First().Grade(); }
    void t46(List<Row> x) { x.TakeWhile(r => true).First().Grade(); }
    void t47(List<Row> x) { x.SkipWhile(r => true).First().Grade(); }
    void t48(List<Row> x) { x.Distinct().First().Grade(); }
    void t49(List<Row> x) { x.DistinctBy(r => 1).First().Grade(); }
    void t50(List<Row> x) { x.ToList().First().Grade(); }
    void t51(List<Row> x) { x.ToArray().First().Grade(); }
    void t52(List<Row> x) { x.AsEnumerable().First().Grade(); }
    void t53(List<Row> x) { x.AsQueryable().First().Grade(); }
    void t54(List<Row> x) { x.AsReadOnly().First().Grade(); }
    void t55(List<Row> x) { x.FindAll(r => true).First().Grade(); }
    void t56(List<Row> x) { x.ToHashSet().First().Grade(); }
    void t57(List<Row> x) { x.Where(r => r.Grade() > 1); }
    void t58(List<Row> x) { x.Select(r => r.Grade()); }
    void t59(List<Row> x) { x.SelectMany(r => new[] { r.Grade() }); }
    void t60(List<Row> x) { x.Any(r => r.Grade() > 1); }
    void t61(List<Row> x) { x.All(r => r.Grade() > 1); }
    void t62(List<Row> x) { x.First(r => r.Grade() > 1); }
    void t63(List<Row> x) { x.FirstOrDefault(r => r.Grade() > 1); }
    void t64(List<Row> x) { x.Last(r => r.Grade() > 1); }
    void t65(List<Row> x) { x.LastOrDefault(r => r.Grade() > 1); }
    void t66(List<Row> x) { x.Single(r => r.Grade() > 1); }
    void t67(List<Row> x) { x.SingleOrDefault(r => r.Grade() > 1); }
    void t68(List<Row> x) { x.Count(r => r.Grade() > 1); }
    void t69(List<Row> x) { x.Sum(r => r.Grade()); }
    void t70(List<Row> x) { x.Min(r => r.Grade()); }
    void t71(List<Row> x) { x.Max(r => r.Grade()); }
    void t72(List<Row> x) { x.MinBy(r => r.Grade()); }
    void t73(List<Row> x) { x.MaxBy(r => r.Grade()); }
    void t74(List<Row> x) { x.Average(r => r.Grade()); }
    void t75(List<Row> x) { x.OrderBy(r => r.Grade()); }
    void t76(List<Row> x) { x.OrderByDescending(r => r.Grade()); }
    void t77(List<Row> x) { x.GroupBy(r => r.Grade()); }
    void t78(List<Row> x) { x.ToDictionary(r => r.Grade()); }
    void t79(List<Row> x) { x.TakeWhile(r => r.Grade() > 1); }
    void t80(List<Row> x) { x.SkipWhile(r => r.Grade() > 1); }
    void t81(List<Row> x) { x.DistinctBy(r => r.Grade()); }
    void t82(List<Row> x) { x.ForEach(r => r.Grade()); }
    void t83(List<Row> x) { x.Find(r => r.Grade() > 1); }
    void t84(List<Row> x) { x.FindAll(r => r.Grade() > 1); }
    void t85(List<Row> x) { x.FindIndex(r => r.Grade() > 1); }
    void t86(List<Row> x) { x.Exists(r => r.Grade() > 1); }
    void t87(List<Row> x) { x.TrueForAll(r => r.Grade() > 1); }
    void t88(List<Row> x) { x.RemoveAll(r => r.Grade() > 1); }
    void t89(IOrderedEnumerable<Row> x) { x.ThenBy(r => r.Grade()); }
    void t90(IOrderedEnumerable<Row> x) { x.ThenByDescending(r => r.Grade()); }
    void t103(List<Row> x) { x.SelectMany(r => new[] { 1 }, (r, i) => r.Grade()); }
    void t104(List<Row> x) { x.ToDictionary(r => 1, r => r.Grade()); }
    // row: Dictionary
    void t91(Dictionary<string, Row> x) { x["k"].Grade(); }
    void t92(IDictionary<string, Row> x) { x["k"].Grade(); }
    void t93(IReadOnlyDictionary<string, Row> x) { x["k"].Grade(); }
    void t94(ConcurrentDictionary<string, Row> x) { x["k"].Grade(); }
    void t95(SortedDictionary<string, Row> x) { x["k"].Grade(); }
    void t96(Dictionary<string, Row> x) { x.GetValueOrDefault("k").Grade(); }
    void t97(ConcurrentDictionary<string, Row> x) { x.GetOrAdd("k", new Row()).Grade(); }
    void t98(Dictionary<string, Row> x) { foreach (var r in x.Values) { r.Grade(); } }
    // row: Lazy
    void t99(Lazy<Row> x) { x.Value.Grade(); }
    void t100(AsyncLocal<Row> x) { x.Value.Grade(); }
    void t101(ThreadLocal<Row> x) { x.Value.Grade(); }
    // row: IEnumerator
    void t102(IEnumerator<Row> x) { x.Current.Grade(); }
}
