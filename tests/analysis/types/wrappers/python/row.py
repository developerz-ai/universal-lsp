class Row:
    def grade(self) -> int:
        return 1


class Other:
    def grade(self) -> int:
        return 2


async def load() -> Row:
    return Row()
