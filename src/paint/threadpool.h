#ifndef PRISMA_PAINT_THREADPOOL_H
#define PRISMA_PAINT_THREADPOOL_H

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace prisma {

// Persistent worker pool for parallel tile compositing and image operations.
// Uses a single generation counter + atomic range stealing so dispatching a batch
// across all hardware cores avoids thread creation and per-tile mutex contention.
class PaintThreadPool {
public:
    static PaintThreadPool& instance() {
        static PaintThreadPool pool;
        return pool;
    }

    size_t workerCount() const noexcept { return workers_.size(); }

    // Executes `fn(index)` for `index` in `[0, count)` across workers + calling thread.
    template <typename Fn>
    void parallelFor(size_t count, size_t minChunk, Fn&& fn) {
        if (count == 0) return;
        if (count <= minChunk || workers_.empty()) {
            for (size_t i = 0; i < count; ++i) fn(i);
            return;
        }

        // Prevent re-entrant deadlock if a worker ever calls parallelFor recursively.
        if (inWorkerThread_) {
            for (size_t i = 0; i < count; ++i) fn(i);
            return;
        }

        const size_t totalThreads = workers_.size() + 1;
        const size_t chunk = std::max<size_t>(1, std::min(minChunk, (count + totalThreads * 4 - 1) / (totalThreads * 4)));

        std::lock_guard<std::mutex> dispatchLock(dispatchMutex_);
        {
            std::lock_guard<std::mutex> lk(queueMutex_);
            jobCount_ = count;
            jobChunk_ = chunk;
            nextIndex_.store(0, std::memory_order_relaxed);
            activeWorkers_.store(static_cast<int>(workers_.size()), std::memory_order_relaxed);
            jobFn_ = [&](size_t idx) { fn(idx); };
            ++generation_;
        }
        cvStart_.notify_all();

        // Calling thread participates directly so small/medium batches never wait on wake latency.
        runChunks();

        // Wait for worker threads to finish their last claimed chunk.
        std::unique_lock<std::mutex> lk(queueMutex_);
        cvDone_.wait(lk, [&]() { return activeWorkers_.load(std::memory_order_acquire) == 0; });
        jobFn_ = nullptr;
    }

private:
    PaintThreadPool() {
        const unsigned hw = std::thread::hardware_concurrency();
        const unsigned workerCount = (hw > 1u) ? std::min<unsigned>(hw - 1u, 15u) : 0u;
        workers_.reserve(workerCount);
        for (unsigned i = 0; i < workerCount; ++i) {
            workers_.emplace_back([this]() { workerLoop(); });
        }
    }

    ~PaintThreadPool() {
        {
            std::lock_guard<std::mutex> lk(queueMutex_);
            stop_ = true;
            ++generation_;
        }
        cvStart_.notify_all();
        for (auto& t : workers_) {
            if (t.joinable()) t.join();
        }
    }

    void runChunks() {
        const size_t count = jobCount_;
        const size_t chunk = jobChunk_;
        while (true) {
            const size_t start = nextIndex_.fetch_add(chunk, std::memory_order_relaxed);
            if (start >= count) break;
            const size_t end = std::min(count, start + chunk);
            for (size_t i = start; i < end; ++i) {
                jobFn_(i);
            }
        }
    }

    void workerLoop() {
        inWorkerThread_ = true;
        uint64_t seenGen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lk(queueMutex_);
                cvStart_.wait(lk, [&]() { return stop_ || generation_ != seenGen; });
                if (stop_) return;
                seenGen = generation_;
            }
            runChunks();
            if (activeWorkers_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                std::lock_guard<std::mutex> lk(queueMutex_);
                cvDone_.notify_one();
            }
        }
    }

    std::mutex dispatchMutex_;
    std::mutex queueMutex_;
    std::condition_variable cvStart_;
    std::condition_variable cvDone_;
    std::vector<std::thread> workers_;

    std::function<void(size_t)> jobFn_;
    size_t jobCount_ = 0;
    size_t jobChunk_ = 1;
    std::atomic<size_t> nextIndex_{0};
    std::atomic<int> activeWorkers_{0};
    uint64_t generation_ = 0;
    bool stop_ = false;

    static inline thread_local bool inWorkerThread_ = false;
};

} // namespace prisma

#endif // PRISMA_PAINT_THREADPOOL_H
