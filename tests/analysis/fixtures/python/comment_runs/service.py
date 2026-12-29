from pkg.store import open_store


def serve():
    store = open_store() or None
    return store.get("k")
