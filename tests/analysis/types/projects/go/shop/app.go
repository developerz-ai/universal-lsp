package shop

func Run(repo *Repo, events Queue) {
	// A declared parameter: Repo.Find, then what Find returns (another
	// file's declared result) and its method.
	repo.Find("a").Get("k")
	// A factory's first result, then a method of what it returns.
	made, err := NewRepo()
	made.Cached().Put("k")
	// A field of a type from another file.
	made.store.Put("k")
	// Unknown stays unknown, a channel by a name of its own: candidates only.
	event := <-events
	event.Get("k")
	_ = err
}
