#include "vdf.h"
#include "create_discriminant.h"

#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <vector>

namespace {

integer MakeFastStorageDiscriminant()
{
    std::vector<uint8_t> challenge_hash({0, 0, 1, 2, 3, 3, 4, 4});
    return CreateDiscriminant(challenge_hash, 1024);
}

}  // namespace

TEST(FastStorageRegressionTest, HelpersComputeBothHalvesAndStop)
{
    set_rounding_mode();
    integer D = MakeFastStorageDiscriminant();
    integer L = root(-D, 4);
    form f = form::generator(D);
    FastAlgorithmCallback weso(1, D, f, true);

    {
        FastStorage storage(&weso);
        storage.SubmitCheckpoint(f, 0);
        storage.SubmitCheckpoint(f, 1 << 15);

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        uint64_t finished = storage.GetFinishedSegment();
        while (finished != (uint64_t{1} << 16) && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            finished = storage.GetFinishedSegment();
        }
        ASSERT_EQ(finished, uint64_t{1} << 16);

        PulmarkReducer reducer;
        for (uint64_t iter_begin : {uint64_t{0}, uint64_t{1} << 15}) {
            form reference = f;
            for (uint64_t iteration = iter_begin; iteration < iter_begin + (1u << 15); iteration++) {
                if (iteration % 10 == 0) {
                    EXPECT_TRUE(*weso.GetForm(iteration, 0) == reference)
                        << "iteration " << iteration;
                }
                nudupl_form(reference, reference, D, L);
                reducer.reduce(reference);
            }
        }
    }

    for (int i = 0; i < 5; i++) {
        FastStorage storage(&weso);
        storage.SubmitCheckpoint(f, 0);
        storage.SubmitCheckpoint(f, 1 << 15);
    }
}
