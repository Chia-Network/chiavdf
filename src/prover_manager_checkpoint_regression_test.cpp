#include "vdf.h"
#include "verifier.h"
#include "create_discriminant.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace {

integer MakeDiscriminant()
{
    std::vector<uint8_t> challenge_hash({0, 0, 1, 2, 3, 3, 4, 4});
    return CreateDiscriminant(challenge_hash, 1024);
}

void MarkFirstWindowFinished(FastStorage& storage)
{
    storage.AddIntermediates(0);
    storage.AddIntermediates(1 << 15);
}

}  // namespace

// FastStorage can mark a 2^16 window finished before the worker stores the
// end checkpoint. Starting the proof then copies the zero form and divides
// by zero. The prover must wait until the worker has reached the window end.
TEST(ProverManagerCheckpointRegressionTest, FastStorageFinishedBeforeCheckpointDoesNotCrash)
{
    set_rounding_mode();
    integer D = MakeDiscriminant();
    form f = form::generator(D);
    FastAlgorithmCallback weso(1, D, f, true);
    FastStorage storage(&weso);
    ProverManager pm(D, &weso, &storage, 1, 1);
    pm.start();

    ASSERT_EQ(mpz_sgn(weso.checkpoints[1].a.impl), 0);
    MarkFirstWindowFinished(storage);
    std::this_thread::sleep_for(std::chrono::seconds(1));

    EXPECT_EQ(mpz_sgn(weso.checkpoints[1].a.impl), 0);
    EXPECT_EQ(storage.GetFinishedSegment(), 1u << 16);
    pm.stop();
}

// After that early FastStorage finish, the same window must still prove once
// the worker has stored the end checkpoint and published its iteration count.
TEST(ProverManagerCheckpointRegressionTest, ProvesAfterWorkerStoresCheckpoint)
{
    set_rounding_mode();
    integer D = MakeDiscriminant();
    integer L = root(-D, 4);
    form f = form::generator(D);
    FastAlgorithmCallback weso(1, D, f, true);
    FastStorage storage(&weso);
    ProverManager pm(D, &weso, &storage, 1, 1);
    pm.start();

    MarkFirstWindowFinished(storage);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    form y = f;
    PulmarkReducer reducer;
    for (int iteration = 1; iteration <= (1 << 16); ++iteration) {
        nudupl_form(y, y, D, L);
        reducer.reduce(y);
        if (iteration % 10 == 0) {
            *weso.GetForm(iteration, 0) = y;
        }
    }
    weso.checkpoints[1] = y;
    weso.iterations = 1 << 16;
    {
        std::lock_guard<std::mutex> lk(new_event_mutex);
        new_event = true;
    }
    new_event_cv.notify_all();

    std::atomic<bool> done{false};
    Proof proof;
    std::thread prover([&] {
        proof = pm.Prove(1 << 16);
        done = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!done && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!done) {
        pm.stop();
        prover.join();
        FAIL() << "Prove did not finish within 30 seconds";
    }
    prover.join();

    std::vector<unsigned char> bytes;
    bytes.insert(bytes.end(), proof.y.begin(), proof.y.end());
    bytes.insert(bytes.end(), proof.proof.begin(), proof.proof.end());
    EXPECT_TRUE(CheckProofOfTimeNWesolowski(
        D, DEFAULT_ELEMENT, bytes.data(), bytes.size(), 1 << 16, 1024, proof.witness_type));
    pm.stop();
}
