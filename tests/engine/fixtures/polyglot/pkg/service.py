from pkg.store import open_store


def serve(store=None):
    store = store or open_store()
    return store.get("k")
