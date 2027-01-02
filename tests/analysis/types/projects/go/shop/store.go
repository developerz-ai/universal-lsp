package shop

type Store struct{}

func (s *Store) Get(key string) string { return key }
func (s *Store) Put(key string)        {}

type Cache struct{}

func (c *Cache) Get(key string) string { return key }
func (c *Cache) Put(key string)        {}

type Queue chan Store
