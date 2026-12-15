package shop

type Repo struct {
	store Store
	cache *Cache
}

func NewRepo() (*Repo, error) { return &Repo{}, nil }

func (r *Repo) Find(key string) *Store { return &r.store }
func (r *Repo) Cached() *Cache        { return r.cache }
