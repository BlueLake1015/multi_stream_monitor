#include "Worker.h"

#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace msm {

struct Worker::State {
    std::function<void()> job;
    std::mutex mutex;
    std::condition_variable condition;
    bool done = false;
};

namespace {

struct Thread { // waits for its next job
    std::mutex mutex;
    std::condition_variable condition;
    std::function<void()> job;
};

struct Pool {
    std::mutex mutex;
    std::vector<Thread *> idle;
};

Pool &pool()
{
    static Pool &p = *new Pool; // the threads may still use it while the program ends
    return p;
}

void loop(Thread *self)
{
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock lock(self->mutex);
            self->condition.wait(lock, [&] { return bool(self->job); });
            job = std::exchange(self->job, nullptr);
        }
        job();
    }
}

} // namespace

Worker::Worker(std::function<void()> job) : state_(std::make_shared<State>())
{
    state_->job = std::move(job);
    Thread *thread = nullptr;
    {
        std::lock_guard lock(pool().mutex);
        if (!pool().idle.empty()) {
            thread = pool().idle.back();
            pool().idle.pop_back();
        }
    }
    if (!thread) {
        thread = new Thread;
        std::thread(loop, thread).detach();
    }
    std::lock_guard lock(thread->mutex);
    thread->job = [state = state_, thread] {
        state->job();
        state->job = nullptr;
        {
            std::lock_guard idleLock(pool().mutex);
            pool().idle.push_back(thread); // a new job waits until loop() asks for it
        }
        std::lock_guard doneLock(state->mutex);
        state->done = true;
        state->condition.notify_all();
    };
    thread->condition.notify_one();
}

void Worker::join()
{
    if (!state_)
        return;
    std::unique_lock lock(state_->mutex);
    state_->condition.wait(lock, [&] { return state_->done; });
    lock.unlock();
    state_.reset();
}

} // namespace msm
