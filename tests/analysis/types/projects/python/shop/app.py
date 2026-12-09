from typing import Optional

from shop.repo import Repo, make_repo
from shop.store import Store


def main(repo: Repo, maybe: Optional[Store]) -> None:
    # An annotated parameter: Repo.find, then what find returns (another
    # file's declared type) and its member.
    repo.find("a").get("k")
    # A factory from another file, then a member of what it returns.
    made = make_repo()
    made.find("b").put("k")
    # Optional[Store]: the member read looks through None.
    maybe.get("k")
    # A class called makes an instance.
    fresh = Store()
    fresh.put("k")
    # Unknown stays unknown: candidates only.
    something = repo.whatever
    something.get("k")
