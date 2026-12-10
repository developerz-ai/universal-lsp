from shop.store import Cache, Store


class Repo:
    def __init__(self, store: Store) -> None:
        self.store = store
        self.cache = Cache()

    def find(self, key: str) -> Store:
        return self.store


def make_repo() -> Repo:
    return Repo(Store())
