// What the standard library hands on, by every type and every entry of the plugin's table. No
// compiler has read it: there was none on the machine it was written on.

// row: Array
func t1(x: [Row]) { for r in x { r.grade() } }
func t2(x: Array<Row>) { for r in x { r.grade() } }
func t3(x: ArraySlice<Row>) { for r in x { r.grade() } }
func t4(x: ContiguousArray<Row>) { for r in x { r.grade() } }
func t5(x: Set<Row>) { for r in x { r.grade() } }
func t6(x: [Row]) { x.first?.grade() }
func t7(x: [Row]) { x.last?.grade() }
func t8(x: [Row]) { x.first(where: { _ in true })?.grade() }
func t9(x: [Row]) { x.last(where: { _ in true })?.grade() }
func t10(x: [Row]) { x.randomElement()?.grade() }
func t11(x: [Row]) { x.min()?.grade() }
func t12(x: [Row]) { x.max()?.grade() }
func t13(x: [Row]) { var y = x; y.popLast()?.grade() }
func t14(x: ArraySlice<Row>) { var y = x; y.popFirst()?.grade() }
func t15(x: [Row]) { var y = x; y.removeFirst().grade() }
func t16(x: [Row]) { var y = x; y.removeLast().grade() }
func t17(x: [Row]) { x.filter { _ in true }.first?.grade() }
func t18(x: [Row]) { x.sorted().first?.grade() }
func t19(x: [Row]) { x.reversed().first?.grade() }
func t20(x: [Row]) { x.dropFirst().first?.grade() }
func t21(x: [Row]) { x.dropLast().first?.grade() }
func t22(x: [Row]) { x.prefix(1).first?.grade() }
func t23(x: [Row]) { x.suffix(1).first?.grade() }
func t24(x: [Row]) { x.shuffled().first?.grade() }
func t25(x: [Row]) { x.forEach { r in r.grade() } }
func t26(x: [Row]) { x.map { r in r.grade() } }
func t27(x: [Row]) { x.compactMap { r in r.grade() } }
func t28(x: [Row]) { x.flatMap { r in [r.grade()] } }
func t29(x: [Row]) { x.filter { r in r.grade() > 1 } }
func t30(x: [Row]) { x.allSatisfy { r in r.grade() > 1 } }
func t31(x: [Row]) { x.first(where: { r in r.grade() > 1 }) }
func t32(x: [Row]) { x.last(where: { r in r.grade() > 1 }) }
func t33(x: [Row]) { x.contains(where: { r in r.grade() > 1 }) }
func t34(x: [Row]) { x.firstIndex(where: { r in r.grade() > 1 }) }
// row: Result
func t35(x: Result<Row, Error>) throws { try x.get().grade() }
// row: Task
func t36(x: Task<Row, Never>) async { await x.value.grade() }
