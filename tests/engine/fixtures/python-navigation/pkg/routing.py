"""Routing helpers used by the cross-language navigation regression."""


tags = ["python"]
API_TOKEN = "python"


def route(selection):
    return selection


def missing_route():
    return route(value=tags)


def use_token():
    return API_TOKEN


def unresolved_name():
    return missing_symbol
