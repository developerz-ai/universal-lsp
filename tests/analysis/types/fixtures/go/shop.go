package shop

type Store struct {
	name string
	hits int
}

func (s *Store) Get(key string) string { return s.name }

type Repo struct {
	store Store
}

func NewRepo(name string) (*Repo, error) {
	return &Repo{store: Store{name: name}}, nil
}

func (r *Repo) Find(key string) *Store { return &r.store }

func Run() {
	repo, err := NewRepo("a")
	found := repo.Find("k")
	value := found.Get("k")
	count := found.hits
	events := make(chan Store)
	event := <-events
	_, _, _, _ = err, value, count, event
}
