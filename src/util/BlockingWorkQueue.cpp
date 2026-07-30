#include "util/BlockingWorkQueue.h"

#include <stdexcept>
#include <utility>

BlockingWorkQueue::BlockingWorkQueue(std::size_t workerCount) {
    if (workerCount == 0) {
        throw std::invalid_argument("BlockingWorkQueue requires workerCount > 0");
    }
    workers_.reserve(workerCount);
    for (std::size_t i = 0; i < workerCount; ++i) {
        workers_.emplace_back([this] { workerMain(); });
    }
}

BlockingWorkQueue::~BlockingWorkQueue() {
    shutdown();
}

void BlockingWorkQueue::submit(std::function<void()> work) {
    if (!work) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            throw std::runtime_error("BlockingWorkQueue is shutting down");
        }
        queue_.push(std::move(work));
    }
    cv_.notify_one();
}

void BlockingWorkQueue::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return;
        }
        stopping_ = true;
    }
    cv_.notify_all();
    for (std::thread& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    workers_.clear();
}

void BlockingWorkQueue::workerMain() {
    for (;;) {
        std::function<void()> work;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_ && queue_.empty()) {
                return;
            }
            work = std::move(queue_.front());
            queue_.pop();
        }
        if (work) {
            work();
        }
    }
}
