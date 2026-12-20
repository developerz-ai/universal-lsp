extension Repo {
    public func spareStore() -> Store { spare ?? primary }
}
