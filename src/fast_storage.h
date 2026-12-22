
// If 'FAST_MACHINE' is set to 1, the machine needs to have a high number
// of CPUs. This will optimize the runtime,
// by not storing any intermediate values in main VDF worker loop.
// Other threads will come back and redo the work, this
// time storing the intermediates as well.
// For machines with small numbers of CPU, setting this to 1 will slow
// down everything, possible even stall.
#ifndef FAST_STORAGE_H
#define FAST_STORAGE_H

#include "prover_event.h"
#include "vdf_new.h"

#include <atomic>
#include <memory>

class FastStorage {
  public:
    FastStorage(FastAlgorithmCallback* weso) {
        this->weso = weso;
        halves_done = std::make_unique<std::atomic<uint8_t>[]>(1 << 18);

        for (int i = 0; i < intermediates_threads; i++) {
            storage_threads.push_back(std::thread([this] {CalculateIntermediatesThread(); }));
        }
    }

    ~FastStorage() {
        {
            std::lock_guard<std::mutex> lk(intermediates_mutex);
            stopped.store(true, std::memory_order_release);
        }
        intermediates_cv.notify_all();
        for (int i = 0; i < storage_threads.size(); i++) {
            storage_threads[i].join();
        }
        std::cout << "Fast storage fully stopped.\n" << std::flush;
    }

    // Each half-window (iter and iter + 2^15 of a 2^16 window) must be reported exactly once, because halves_done counts reports.
    void AddIntermediates(uint64_t iter) {
        int bucket = iter / (1 << 16);
        halves_done[bucket].fetch_add(1, std::memory_order_acq_rel);
        // Wake on every half-window. Two threads can finish the two halves
        // together, and a check that both flags are set can miss the wakeup.
        // The prover re-reads the half count and starts a window only when
        // both halves are stored.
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
                    if (stopped.load(std::memory_order_acquire)) return;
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
        uint64_t iter = intermediates_iter;
        while (iter / (1 << 16) < (1 << 18) &&
               halves_done[iter / (1 << 16)].load(std::memory_order_acquire) == 2) {
            iter += (1 << 16);
        }
        intermediates_iter = iter;
        return iter;
    }

    void CalculateIntermediatesThread() {
        while (!stopped.load(std::memory_order_acquire)) {
            {
                std::unique_lock<std::mutex> lk(intermediates_mutex);
                intermediates_cv.wait(lk, [&] {
                    return (!pending_intermediates.empty() || stopped.load(std::memory_order_acquire));
                });
                if (!stopped.load(std::memory_order_acquire)) {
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
    std::unique_ptr<std::atomic<uint8_t>[]> halves_done;
    std::atomic<bool> stopped{false};
    std::map<uint64_t, form> pending_intermediates;
    int intermediates_threads = 6;
    std::mutex intermediates_mutex;
    std::condition_variable intermediates_cv;
    // Accessed by the prover event-loop thread only.
    uint64_t intermediates_iter = 0;
};

#endif // FAST_STORAGE_H
