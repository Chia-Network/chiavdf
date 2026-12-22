#ifndef PROVER_EVENT_H
#define PROVER_EVENT_H

#include <condition_variable>
#include <mutex>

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

#endif // PROVER_EVENT_H
