#ifndef BLOCKING_WORK_QUEUE_H
#define BLOCKING_WORK_QUEUE_H

#include <cstddef>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

class BlockingWorkQueue {
public:
    static constexpr std::size_t kDefaultWorkerCount = 4;

    explicit BlockingWorkQueue(std::size_t workerCount = kDefaultWorkerCount);
    ~BlockingWorkQueue();

    BlockingWorkQueue(const BlockingWorkQueue&) = delete;
    BlockingWorkQueue& operator=(const BlockingWorkQueue&) = delete;

    void submit(std::function<void()> work);
    void shutdown();

private:
    void workerMain();

    std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<std::function<void()>> queue_;
    std::vector<std::thread> workers_;
    bool stopping_ = false;
};

#endif
