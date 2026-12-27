from celery import Task, shared_task


class Resize(Task):
    def run(self, width):
        return width


@shared_task
def sweep(limit):
    return limit


def send(task):
    Resize().delay(1)
    sweep.delay(1)
    task.delay(1)
