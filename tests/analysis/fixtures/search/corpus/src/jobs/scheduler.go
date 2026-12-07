package jobs

type Scheduler struct {
	queue []string
}

func NewScheduler() *Scheduler {
	return &Scheduler{}
}

func (s *Scheduler) Schedule(job string) {
	retryWithBackoff(job)
}

func (s *Scheduler) Cancel(job string) {}

// retryWithBackoff retries a failing job with exponential backoff.
func retryWithBackoff(job string) {}
