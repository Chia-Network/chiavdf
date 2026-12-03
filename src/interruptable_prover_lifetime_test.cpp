#include "vdf.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <thread>

// The lifetime tests do not verify proof math, so use a cheap discriminant and
// a one-iteration segment to keep them fast.
class InterruptableProverLifetime : public ::testing::Test {
  protected:
    void SetUp() override {
        set_rounding_mode();
        d = integer(-23);
        f = form::generator(d);
        seg = Segment(0, 1, f, f);
    }

    integer d;
    form f;
    Segment seg;
};

TEST_F(InterruptableProverLifetime, DestructorBeforeStartIsSafe) {
    FastAlgorithmCallback callback(1, d, f, false);
    {
        InterruptableProver prover(seg, d, &callback);
        EXPECT_FALSE(prover.IsFinished());
    }
}

TEST_F(InterruptableProverLifetime, StopBeforeStartIsIdempotent) {
    FastAlgorithmCallback callback(1, d, f, false);
    InterruptableProver prover(seg, d, &callback);

    EXPECT_NO_THROW(prover.stop());
    EXPECT_NO_THROW(prover.stop());
    EXPECT_TRUE(prover.IsFinished());
}

TEST_F(InterruptableProverLifetime, StopAfterStartIsIdempotent) {
    FastAlgorithmCallback callback(1, d, f, false);
    InterruptableProver prover(seg, d, &callback);

    prover.start();
    EXPECT_NO_THROW(prover.stop());
    EXPECT_NO_THROW(prover.stop());
    EXPECT_TRUE(prover.IsFinished());
}

TEST(ProverWorker, StartIsSingleShot) {
    int runs = 0;
    ProverWorker worker;

    worker.Start([&] { ++runs; });
    worker.Join();
    worker.Start([&] { ++runs; });
    worker.Join();
    EXPECT_EQ(runs, 1);
}

TEST_F(InterruptableProverLifetime, DestructorWakesPausedWorker) {
    FastAlgorithmCallback callback(1, d, f, false);
    auto prover = std::make_unique<InterruptableProver>(seg, d, &callback);
    prover->pause();
    prover->start();

    // Let the worker reach the paused condition-variable wait. A shorter sleep
    // can only make this test weaker, never cause a spurious failure.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    std::atomic<bool> destruction_complete{false};
    std::thread watchdog([&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!destruction_complete && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!destruction_complete) {
            std::cerr << "InterruptableProver destructor did not wake a paused worker\n";
            std::_Exit(EXIT_FAILURE);
        }
    });

    prover.reset();

    destruction_complete = true;
    watchdog.join();
}

TEST_F(InterruptableProverLifetime, DestructorJoinsNaturallyFinishedWorker) {
    FastAlgorithmCallback callback(1, d, f, false);
    {
        InterruptableProver prover(seg, d, &callback);
        prover.start();

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!prover.IsFinished() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(prover.IsFinished());
    }
}
