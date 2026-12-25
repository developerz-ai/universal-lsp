# What is a test: by its class, by its name alone, or by both.


class Probe:
    def test_connection(self):
        return True

    @staticmethod
    def test_port():
        return 1


class ProbeCase(TestCase):
    def test_port(self):
        pass


def test_probe():
    assert Probe()
