from pkg.service import serve


def test_serve():
    assert serve() == "k"
