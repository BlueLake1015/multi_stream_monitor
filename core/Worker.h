#pragma once

#include <functional>
#include <memory>

namespace msm {

// Like std::thread, but the threads are used again and never end. libsrt has an object per
// thread that is destroyed when the thread ends; in DLLs built with MinGW, as most FFmpeg
// builds for Windows are, this damages the heap. Everything that may touch SRT runs here.
class Worker {
public:
    Worker() = default;
    explicit Worker(std::function<void()> job);
    ~Worker() { join(); }
    Worker(Worker &&) = default;
    Worker &operator=(Worker &&other)
    {
        join();
        state_ = std::move(other.state_);
        return *this;
    }

    void join(); // waits for the end of the job

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace msm
