class Store:
    def get(self, key):
        return key


def open_store():
    return Store()
