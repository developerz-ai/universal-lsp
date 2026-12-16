// The registry's admission policy, split from registry_test.cpp to keep both
// files one read (scripts/lint/max-file-loc.ts). Included inside the
// RegistryTest fixture of registry_test.cpp; uses its helpers and FakeClock.

TEST_F(RegistryTest, AnAttachedSessionPastTheGraceIsEvicted) {
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto o = options();
    o.grace = 10min;
    session::WorkspaceRegistry registry(o);
    const session::Lease lease = registry.acquire(repo("a"));
    auto host = registry.find(repo("a"));
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);

    // Detachment grace must not evict an attached session; only the idle
    // clock (last request) may, and only after `idle`.
    EXPECT_EQ(registry.sessions(), 1U);
    clock_.advance(11min);
    EXPECT_EQ(registry.tick(true), 0U) << "still attached: detachment grace does not apply";
    clock_.advance(49min + 1s);
    EXPECT_EQ(registry.tick(true), 1U) << "an attached session does not keep it alive";
    EXPECT_EQ(host->state(), HostState::evicted);
    EXPECT_EQ(registry.sessions(), 1U) << "the lease still exists, just no index";

    // The attached session's next request reloads from the cache.
    EXPECT_EQ(host->state(), HostState::evicted);
    const auto back = lease.host().prepare({{}, "alphaFn4"}, {}, deadline);
    ASSERT_FALSE(back.timed_out);
    EXPECT_TRUE(finds(*back.snapshot, "alphaFn4"));
    EXPECT_EQ(lease.host().state(), HostState::warm);
}

TEST_F(RegistryTest, AColdIndexHasADaemonWideCap) {
    for (const char* name : {"a", "b", "c"}) {
        test::make_chain_repo(repo(name), "alpha", 8);
    }
    auto o = options();
    o.max_cold_indexes = 1;
    // One watcher factory shared by all three hosts; a latch holds the first
    // host inside its load, so its slot stays occupied while the others ask.
    std::promise<void> entered;
    std::promise<void> release;
    auto release_future = release.get_future().share();
    std::mutex watch_mutex;
    bool first = true;
    o.host.watcher = [&](const fs::path&) {
        {
            const std::scoped_lock lock(watch_mutex);
            if (first) {
                first = false;
                entered.set_value();
            }
        }
        static_cast<void>(release_future.wait_for(2s));
        return std::make_unique<watch::NullWatcher>();
    };
    session::WorkspaceRegistry registry(o);
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    const session::Lease c = registry.acquire(repo("c"));

    // Admission itself, not a wall-clock race, is what the cap controls.
    a.host().set_waiting_request(true);
    b.host().set_waiting_request(true);
    c.host().set_waiting_request(true);
    EXPECT_TRUE(registry.admit_cold_index(registry.find(repo("a"))));
    EXPECT_EQ(registry.cold_indexes_in_flight(), 1U);
    EXPECT_FALSE(registry.admit_cold_index(registry.find(repo("b"))));
    EXPECT_FALSE(registry.admit_cold_index(registry.find(repo("c"))));
    EXPECT_EQ(registry.cold_indexes_in_flight(), 1U);

    // A host that loaded releases its slot; a third host cannot take two.
    auto future_a = std::async(std::launch::async, [&] { return a.host().settle({}, deadline); });
    ASSERT_EQ(entered.get_future().wait_for(deadline), std::future_status::ready);
    release.set_value();
    ASSERT_FALSE(future_a.get().timed_out);
    EXPECT_EQ(a.host().state(), HostState::warm);
    registry.tick();
    EXPECT_TRUE(registry.admit_cold_index(registry.find(repo("b"))))
        << "a released the only slot when its load finished";
    EXPECT_FALSE(registry.admit_cold_index(registry.find(repo("c"))));
    EXPECT_EQ(b.host().settle({}, deadline).timed_out, false);
    registry.tick();
    EXPECT_TRUE(registry.admit_cold_index(registry.find(repo("c"))));
    EXPECT_EQ(c.host().settle({}, deadline).timed_out, false);
    a.host().set_waiting_request(false);
    b.host().set_waiting_request(false);
    c.host().set_waiting_request(false);
}

TEST_F(RegistryTest, ARequestWithinTheIdleWindowKeepsTheHostWarm) {
    // interact() on each request refreshes last_interaction_ns_. An attached
    // session is not enough (see AnAttachedSessionPastTheGraceIsEvicted), but
    // a session that keeps asking must not be evicted mid-session.
    test::make_chain_repo(repo("a"), "alpha", 5);
    auto o = options();
    o.idle = 10min;
    session::WorkspaceRegistry registry(o);
    const session::Lease lease = registry.acquire(repo("a"));
    auto host = registry.find(repo("a"));
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);

    for (int round = 0; round < 3; ++round) {
        clock_.advance(9min);
        const auto answer = lease.host().prepare({{}, "alphaFn0"}, {}, deadline);
        ASSERT_FALSE(answer.timed_out);
        EXPECT_EQ(registry.tick(true), 0U) << "a recent request postpones eviction";
    }
    EXPECT_EQ(host->state(), HostState::warm);

    // Once requests stop, the idle window runs from the last one.
    clock_.advance(11min);
    EXPECT_EQ(registry.tick(true), 1U);
    EXPECT_EQ(host->state(), HostState::evicted);
}

TEST_F(RegistryTest, AWaitingRequestIsAdmittedBeforeBackgroundOnlyHosts) {
    for (const char* name : {"a", "b"}) {
        test::make_chain_repo(repo(name), "alpha", 8);
    }
    auto o = options();
    o.max_cold_indexes = 1;
    // Both hosts are cold; only b has a request waiting. The registry's tick
    // must offer b the single slot, leaving a for a later tick.
    std::promise<void> entered;
    std::promise<void> release;
    auto release_future = release.get_future().share();
    o.host.watcher = [&](const fs::path&) {
        entered.set_value();
        static_cast<void>(release_future.wait_for(2s));
        return std::make_unique<watch::NullWatcher>();
    };
    session::WorkspaceRegistry registry(o);
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    b.host().set_waiting_request(true);
    // tick() starts the load synchronously; the watcher blocks until the
    // assertion has observed which host won the only slot.
    auto ticking = std::async(std::launch::async, [&] { registry.tick(); });
    ASSERT_EQ(entered.get_future().wait_for(deadline), std::future_status::ready);
    EXPECT_TRUE(b.host().has_thread()) << "the waiting request wins the only slot";
    EXPECT_FALSE(a.host().has_thread()) << "background load waits";
    EXPECT_EQ(registry.cold_indexes_in_flight(), 1U);
    release.set_value();
    ticking.get();
    EXPECT_FALSE(b.host().settle({}, deadline).timed_out);
    b.host().set_waiting_request(false);
}
