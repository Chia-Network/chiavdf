#ifndef PROVERS_H
#define PROVERS_H

#include "prover_base.hpp"
#include "callback.h"

// Owns a prover worker thread. Start() is single-shot and Join() is idempotent.
// These methods must be called from the prover's owner thread. The owner must
// join the worker before destruction.
class ProverWorker {
  public:
    ProverWorker() = default;

    ProverWorker(const ProverWorker&) = delete;
    ProverWorker& operator=(const ProverWorker&) = delete;

    template <typename Fn>
    void Start(Fn fn) {
        if (started) {
            return;
        }
        worker = std::thread(fn);
        started = true;
    }

    void Join() {
        if (worker.joinable()) {
            worker.join();
        }
    }

  private:
    std::thread worker;
    bool started = false;
};

class OneWesolowskiProver : public Prover {
  public:
    OneWesolowskiProver(Segment segm, integer D, form* intermediates, std::atomic<bool>& stop_signal)
        : Prover(segm, D), stop_signal(stop_signal)
    {
        this->intermediates = intermediates;
        if (num_iterations >= (1 << 16)) {
            ApproximateParameters(num_iterations, l, k);
        } else {
            k = 10;
            l = 1;
        }
    }

    form GetForm(uint64_t iteration) {
        return intermediates[iteration];
    }

    void start() {
        GenerateProof();
    }

    void stop() {
    }

    bool PerformExtraStep() {
        return !stop_signal;
    }

    void OnFinish() {
        is_finished = true;
    }

  private:
    form* intermediates;
    std::atomic<bool>& stop_signal;
};

class TwoWesolowskiProver : public Prover{
  public:
    TwoWesolowskiProver(Segment segm, integer D, TwoWesolowskiCallback* weso, std::atomic<bool>& stop_signal):
        Prover(segm, D), stop_signal(stop_signal)
    {
        this->weso = weso;
        this->done_iterations = segm.start;
        k = 10;
        l = (segm.length < 10000000) ? 1 : 10;
    }

    ~TwoWesolowskiProver() {
        stop();
    }

    void start() {
        worker.Start([this] { GenerateProof(); });
    }

    virtual form GetForm(uint64_t i) {
        const uint64_t power = done_iterations + i * k * l;
        return weso->GetFormCopy(power);
    }

    void stop() {
        worker.Join();
    }

    bool PerformExtraStep() {
        return !stop_signal;
    }

    void OnFinish() {
        is_finished = true;
    }

  private:
    TwoWesolowskiCallback* weso;
    std::atomic<bool>& stop_signal;
    uint64_t done_iterations;
    ProverWorker worker;
};

extern bool new_event;
extern std::mutex new_event_mutex;
extern std::condition_variable new_event_cv;

class InterruptableProver: public Prover {
  public:
    InterruptableProver(Segment segm, integer D, FastAlgorithmCallback* weso) : Prover(segm, D) {
        this->weso = weso;
        this->done_iterations = segm.start;
        this->bucket = segm.GetSegmentBucket();
        if (segm.length <= (1 << 16))
            k = 10;
        else
            k = 12;
        if (segm.length <= (1 << 18))
            l = 1;
        else
            l = (segm.length >> 18);
        is_paused = false;
        is_fully_finished = false;
    }

    ~InterruptableProver() {
        stop();
    }

    form GetForm(uint64_t i) {
        return *weso->GetForm(done_iterations + i * k * l, bucket);
    }

    void start() {
        worker.Start([this] { GenerateProof(); });
    }

    // Owner-thread only; safe to call repeatedly.
    void stop() {
        {
            std::lock_guard<std::mutex> lk(m);
            is_finished = true;
            is_fully_finished = true;
        }
        cv.notify_one();
        worker.Join();
    }

    bool PerformExtraStep() {
        if (is_finished) {
            return false;
        }
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [&] {
            return !is_paused || is_finished;
        });
        return !is_finished;
    }

    void pause() {
        std::lock_guard<std::mutex> lk(m);
        is_paused = true;
    }

    void resume() {
        {
            std::lock_guard<std::mutex> lk(m);
            is_paused = false;
        }
        cv.notify_one();
    }

    bool IsRunning() {
        return !is_paused;
    }

    bool IsFullyFinished() {
        return is_fully_finished;
    }

    void OnFinish() {
        is_finished = true;
        if (!is_fully_finished) {
            // Notify event loop a proving thread is free.
            {
                std::lock_guard<std::mutex> lk(new_event_mutex);
                new_event = true;
            }
            new_event_cv.notify_one();
            is_fully_finished = true;
        }
    }

  private:
    FastAlgorithmCallback* weso;
    std::condition_variable cv;
    std::mutex m;
    bool is_paused;
    std::atomic<bool> is_fully_finished;
    uint64_t done_iterations;
    int bucket;
    ProverWorker worker;
};

#endif // PROVERS_H
