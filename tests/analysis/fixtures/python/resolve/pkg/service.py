import os
from pkg.models import Base
from . import util


class Service(Base):
    def __init__(self, base: Base):
        self.base = base

    def run(self):
        self.save()
        self.base.validate()
        util.helper()
        os.getcwd()


def build(tags=None):
    def read_tags(tags):
        return tags

    def inner(tags):
        return tags

    read_tags(inner(), tags=tags)
    return read_tags(tags=tags)


build()
