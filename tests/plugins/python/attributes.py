"""A parameter's type hint belongs to its own function.

`self.title = title` must not carry `title: str` out of `__init__`: in
`rename` and `shout` the name `title` is another variable, and `title.upper()`
there has no known receiver type.
"""


class Tagged:
    def __init__(self, title: str, count: int = 0) -> None:
        self.title = title
        self.count = count
        self.label = title.upper()

    def rename(self, title):
        return title.upper()

    def shout(self):
        title = self.load()
        return title.upper()

    def load(self):
        return self.title
