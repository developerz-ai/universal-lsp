class Store:
    def get(self, key: str) -> str:
        return key

    def put(self, key: str) -> None:
        pass


class Cache:
    def get(self, key: str) -> str:
        return key

    def put(self, key: str) -> None:
        pass
