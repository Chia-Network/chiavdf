
// If 'FAST_MACHINE' is set to 1, the machine needs to have a high number
// of CPUs. This will optimize the runtime,
// by not storing any intermediate values in main VDF worker loop.
// Other threads will come back and redo the work, this
// time storing the intermediates as well.
// For machines with small numbers of CPU, setting this to 1 will slow
// down everything, possible even stall.
#ifndef FAST_STORAGE_H
#define FAST_STORAGE_H

#include "vdf_new.h"

#include <atomic>
#include <memory>

extern bool new_event;
extern std::mutex new_event_mutex;
extern std::condition_variable new_event_cv;

inline void NotifyNewEvent()
{
    {
        std::lock_guard<std::mutex> lk(new_event_mutex);
        new_event = true;
    }
    new_event_cv.notify_all();
}

class FastStorage {
  public:
    FastStorage(FastAlgorithmCallback* weso) {
        stopped = false;
        this->weso = weso;
        intermediates_stored = std::make_unique<std::atomic<bool>[]>(1 << 19);
        for (int i = 0; i < (1 << 19); i++)
            intermediates_stored[i].store(false, std::memory_order_relaxed);

        for (int i = 0; i < intermediates_threads; i++) {
            storage_threads.push_back(std::thread([this] {CalculateIntermediatesThread(); }));
        }
    }

    ~FastStorage() {
        {
            std::lock_guard<std::mutex> lk(intermediates_mutex);
            stopped = true;
        }
        intermediates_cv.notify_all();
        for (int i = 0; i < storage_threads.size(); i++) {
            storage_threads[i].join();
        }
        std::cout << "Fast storage fully stopped.\n" << std::flush;
    }

    void AddIntermediates(uint64_t iter) {
        int bucket = iter / (1 << 16);
        int subbucket = 0;
        if (iter % (1 << 16))
            subbucket = 1;
        intermediates_stored[2 * bucket + subbucket].store(true, std::memory_order_release);
        // Wake on every half-window. Two threads can finish the two halves
        // together, and a check that both flags are set can miss the wakeup.
        // The prover re-reads the flags and starts a window only when both
        // halves are stored.
        NotifyNewEvent();
    }

    void CalculateIntermediatesInner(form y, uint64_t iter_begin) {
        PulmarkReducer reducer;
        integer& D = weso->D;
        integer& L = weso->L;
        int segments = weso->segments;
        for (uint64_t iteration = iter_begin; iteration < iter_begin + (1 << 15); iteration++) {
            for (int i = 0; i < segments; i++) {
                uint64_t power_2 = 1LL << (16 + 2 * i);
                int kl = (i == 0) ? 10 : (12 * (power_2 >> 18));
                if ((iteration % power_2) % kl == 0) {
                    if (stopped) return;
                    form* mulf = weso->GetForm(iteration, i);
                    weso->SetForm(NL_FORM, &y, mulf, /*reduced=*/false);
                }
            }
            nudupl_form(y, y, D, L);
            reducer.reduce(y);
        }
        AddIntermediates(iter_begin);
    }

    void SubmitCheckpoint(form y_ret, uint64_t iteration) {
        {
            std::lock_guard<std::mutex> lk(intermediates_mutex);
            pending_intermediates[iteration] = y_ret;
        }
        intermediates_cv.notify_all();
    }

    // Called from the prover thread only.
    uint64_t GetFinishedSegment() {
        uint64_t iter = intermediates_iter.load(std::memory_order_relaxed);
        while (intermediates_stored[2 * (iter / (1 << 16))].load(std::memory_order_acquire) &&
               intermediates_stored[2 * (iter / (1 << 16)) + 1].load(std::memory_order_acquire)) {
                    iter += (1 << 16);
                }
        intermediates_iter.store(iter, std::memory_order_relaxed);
        return iter;
    }

    void CalculateIntermediatesThread() {
        while (!stopped) {
            {
                std::unique_lock<std::mutex> lk(intermediates_mutex);
                intermediates_cv.wait(lk, [&] {
                    return (!pending_intermediates.empty() || stopped);
                });
                if (!stopped) {
                    uint64_t iter_begin = (*pending_intermediates.begin()).first;
                    form y = (*pending_intermediates.begin()).second;
                    pending_intermediates.erase(pending_intermediates.begin());
                    lk.unlock();
                    CalculateIntermediatesInner(y, iter_begin);
                }
            }
        }
    }

  private:
    std::vector<std::thread> storage_threads;
    FastAlgorithmCallback* weso;
    std::unique_ptr<std::atomic<bool>[]> intermediates_stored;
    bool stopped;
    std::map<uint64_t, form> pending_intermediates;
    int intermediates_threads = 6;
    std::mutex intermediates_mutex;
    std::condition_variable intermediates_cv;
    std::atomic<uint64_t> intermediates_iter{0};
};

#endif // FAST_STORAGE_H
