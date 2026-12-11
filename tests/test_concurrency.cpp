/**
 * @file test_concurrency.cpp
 * @brief Unit tests for Gaze::Concurrency::AtomicMailbox and Gaze::Concurrency::Pool
 */

#include "doctest.h"
#include "concurrency/atomic_mailbox.hpp"
#include "concurrency/pool.hpp"
#include "raw_frame.hpp"
#include <thread>
#include <vector>
#include <chrono>
#include <atomic>

using namespace Gaze::Concurrency;

TEST_CASE("AtomicMailbox basic put and take lifecycle") {
    AtomicMailbox<int> mailbox;

    CHECK_FALSE(mailbox.is_pending());

    int val = 0;
    CHECK_FALSE(mailbox.take(val));

    mailbox.put(42);
    CHECK(mailbox.is_pending());

    CHECK(mailbox.take(val));
    CHECK(val == 42);
    CHECK_FALSE(mailbox.is_pending());

    // Second take should return false
    CHECK_FALSE(mailbox.take(val));
}

TEST_CASE("AtomicMailbox latest-value overwrite semantics") {
    AtomicMailbox<int> mailbox;

    mailbox.put(10);
    mailbox.put(20);
    mailbox.put(30);

    CHECK(mailbox.is_pending());

    int val = 0;
    CHECK(mailbox.take(val));
    CHECK(val == 30);
    CHECK_FALSE(mailbox.is_pending());
}

TEST_CASE("AtomicMailbox clear semantics") {
    AtomicMailbox<int> mailbox;

    mailbox.put(99);
    CHECK(mailbox.is_pending());

    mailbox.clear();
    CHECK_FALSE(mailbox.is_pending());

    int val = -1;
    CHECK_FALSE(mailbox.take(val));
    CHECK(val == -1);
}

TEST_CASE("AtomicMailbox multi-threaded producer consumer stress") {
    AtomicMailbox<uint64_t> mailbox;
    std::atomic<bool> stop_flag{false};
    std::atomic<uint64_t> consumed_count{0};
    uint64_t last_consumed = 0;
    bool order_violation = false;

    // Consumer thread
    std::thread consumer([&]() {
        while (!stop_flag.load(std::memory_order_relaxed)) {
            uint64_t item = 0;
            if (mailbox.take(item)) {
                if (item < last_consumed) {
                    order_violation = true;
                }
                last_consumed = item;
                consumed_count.fetch_add(1, std::memory_order_relaxed);
            }
            std::this_thread::yield();
        }
        // Drain any remaining
        uint64_t item = 0;
        if (mailbox.take(item)) {
            if (item < last_consumed) {
                order_violation = true;
            }
            consumed_count.fetch_add(1, std::memory_order_relaxed);
        }
    });

    // Producer thread
    const uint64_t total_items = 2000;
    for (uint64_t i = 1; i <= total_items; ++i) {
        mailbox.put(i);
        if (i % 100 == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    stop_flag.store(true, std::memory_order_relaxed);
    consumer.join();

    CHECK_FALSE(order_violation);
    CHECK(consumed_count.load() > 0);
}

TEST_CASE("Pool basic take and release lifecycle") {
    struct TestData {
        int id = 0;
        float value = 0.0f;
    };

    Pool<TestData, 3> pool;
    CHECK(pool.size == 3);

    TestData* item1 = pool.take();
    REQUIRE(item1 != nullptr);
    item1->id = 1;
    item1->value = 1.5f;

    TestData* item2 = pool.take();
    REQUIRE(item2 != nullptr);
    item2->id = 2;

    TestData* item3 = pool.take();
    REQUIRE(item3 != nullptr);
    item3->id = 3;

    // Pool is now exhausted
    TestData* item4 = pool.take();
    CHECK(item4 == nullptr);

    // Release item2 and verify it can be taken again
    pool.release(item2);

    TestData* item_reused = pool.take();
    REQUIRE(item_reused == item2);
    CHECK(item_reused->id == 2);

    // Release all
    pool.release(item1);
    pool.release(item3);
    pool.release(item_reused);

    // Verify all 3 can be checked out again
    TestData* a = pool.take();
    TestData* b = pool.take();
    TestData* c = pool.take();
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    REQUIRE(c != nullptr);
    CHECK(pool.take() == nullptr);

    pool.release(a);
    pool.release(b);
    pool.release(c);
}

TEST_CASE("Pool multi-threaded checkout and release stress") {
    struct FrameBuffer {
        uint64_t sequence = 0;
        char buffer[128];
    };

    Pool<FrameBuffer, 4> pool;
    std::atomic<bool> stop_flag{false};
    std::atomic<uint64_t> successful_passes{0};

    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&pool, &stop_flag, &successful_passes, t]() {
            uint64_t seq = 0;
            while (!stop_flag.load(std::memory_order_relaxed)) {
                FrameBuffer* frame = pool.take();
                if (frame) {
                    frame->sequence = ++seq;
                    std::this_thread::yield();
                    pool.release(frame);
                    successful_passes.fetch_add(1, std::memory_order_relaxed);
                } else {
                    std::this_thread::yield();
                }
            }
        });
    }

    const auto start = std::chrono::steady_clock::now();
    while (true) {
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if (elapsed >= std::chrono::milliseconds(20) && successful_passes.load(std::memory_order_relaxed) >= 100) {
            break;
        }
        if (elapsed >= std::chrono::seconds(2)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    stop_flag.store(true, std::memory_order_relaxed);

    for (auto& w : workers) {
        w.join();
    }

    CHECK(successful_passes.load() > 50);
}

TEST_CASE("AtomicMailbox put returns evicted slot on overwrite") {
    AtomicMailbox<int*> mailbox;
    int a = 1, b = 2, c = 3;

    CHECK_FALSE(mailbox.put(&a).has_value());

    auto evicted_b = mailbox.put(&b);
    REQUIRE(evicted_b.has_value());
    CHECK(*evicted_b == &a);

    auto evicted_c = mailbox.put(&c);
    REQUIRE(evicted_c.has_value());
    CHECK(*evicted_c == &b);

    int* latest = nullptr;
    REQUIRE(mailbox.take(latest));
    CHECK(latest == &c);
    CHECK_FALSE(mailbox.put(&a).has_value());
}

TEST_CASE("Pool release validates ownership and double-release") {
    struct Slot {
        int value = 0;
    };

    Pool<Slot, 2> pool;
    Slot* s1 = pool.take();
    Slot* s2 = pool.take();
    REQUIRE(s1 != nullptr);
    REQUIRE(s2 != nullptr);

    Slot foreign;
    CHECK_FALSE(pool.release(nullptr));
    CHECK_FALSE(pool.release(&foreign));

    // Busy slots must remain unavailable after invalid release attempts
    CHECK(pool.take() == nullptr);

    CHECK(pool.release(s1));
    // Double release must return false cleanly
    CHECK_FALSE(pool.release(s1));

    Slot* s3 = pool.take();
    CHECK(s3 == s1);
    CHECK(pool.release(s3));
    CHECK(pool.release(s2));

    // Direct slot index lookup via canonical get()
    CHECK(pool.get(0) == s1);
    CHECK(pool.get(1) == s2);
    CHECK(pool.get(2) == nullptr);
}

TEST_CASE("AtomicMailbox eviction releases overwritten RawFrameLease slots cleanly") {
    std::atomic<int> released_count{0};
    auto rel_fn = [](void *handle) {
        static_cast<std::atomic<int> *>(handle)->fetch_add(1, std::memory_order_relaxed);
    };

    struct LeaseSlot {
        Gaze::RawFrameLease lease;
    };
    std::vector<uint8_t> dummy(16 * 16 * 3, 99);
    Pool<LeaseSlot, 3> pool;
    AtomicMailbox<LeaseSlot *> mailbox;

    for (int i = 0; i < 6; ++i) {
        LeaseSlot *slot = pool.take();
        REQUIRE(slot != nullptr);
        slot->lease.view = Gaze::RawFrameView::from_bgr8(dummy.data(), 16, 16);
        slot->lease.timestamp = 0.016 * i;
        slot->lease.native_handle = &released_count;
        slot->lease.release_fn = rel_fn;
        if (auto evicted = mailbox.put(slot)) {
            (*evicted)->lease.reset();
            CHECK(pool.release(*evicted));
        }
    }

    CHECK(released_count.load() == 5);
    LeaseSlot *final_slot = nullptr;
    REQUIRE(mailbox.take(final_slot));
    REQUIRE(final_slot != nullptr);
    final_slot->lease.reset();
    CHECK(pool.release(final_slot));
    CHECK(released_count.load() == 6);
}
