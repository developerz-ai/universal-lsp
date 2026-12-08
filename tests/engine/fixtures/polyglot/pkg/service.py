from pkg.store import open_store


def serve():
    store = open_store()
    return store.get("k")
