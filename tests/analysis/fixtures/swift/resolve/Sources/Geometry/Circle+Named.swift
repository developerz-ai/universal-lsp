protocol Named {}

extension Circle: Named {
    func tripled() -> Double {
        return scale() * 3
    }
}
