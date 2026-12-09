import os
from fastapi import APIRouter
from .models import Base as ModelBase

router = APIRouter()
DATABASE_URL = os.environ["DATABASE_URL"]
DEBUG = os.environ.get("DEBUG", "0") == "1"


class User(ModelBase):
    """A user row."""

    __tablename__ = "users"

    def display(self):
        return self.name


@router.get("/users/{user_id}")
async def show_user(user_id: int) -> User:
    return load(user_id)


def load(user_id):
    return User()


def build(tags=None):
    def read_tags(tags):
        return tags

    return read_tags(tags=tags)


def _private_helper():
    return os.getenv("HOME")


urlpatterns = [path("users/<int:id>/", show_user)]


class TestViews:
    def test_show_user(self):
        assert show_user(1)
        build(tags="users")
