// Background work + main-thread callbacks. UI code never blocks: it submits work, and the
// result is delivered on the main thread during drain_main() (once per frame).
// workers == 0 runs work inline at submit time (deterministic tests); results are still
// delivered through drain_main().
#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace util {

// Owners (screens) hold one; callbacks submitted with it are dropped if the owner is gone.
// Only touched on the main thread.
class Lifetime {
public:
    Lifetime() : alive_(std::make_shared<bool>(true)) {}
    ~Lifetime() { *alive_ = false; }
    Lifetime(const Lifetime&) = delete;
    Lifetime& operator=(const Lifetime&) = delete;
    std::shared_ptr<bool> token() const { return alive_; }
private:
    std::shared_ptr<bool> alive_;
};

class Executor {
public:
    explicit Executor(size_t workers) {
        for (size_t i = 0; i < workers; ++i) threads_.emplace_back([this] { loop(); });
    }
    ~Executor() { stop(); }
    // Stops and joins the workers; queued work is dropped. Call before destroying anything
    // the work touches. Idempotent. After stop(), submit() runs work inline.
    void stop() {
        { std::lock_guard<std::mutex> l(m_); stop_ = true; }
        cv_.notify_all();
        for (auto& t : threads_) t.join();
        threads_.clear();
    }
    Executor(const Executor&) = delete;
    Executor& operator=(const Executor&) = delete;

    void submit(std::function<void()> fn) {
        if (threads_.empty()) { fn(); return; }
        { std::lock_guard<std::mutex> l(m_); work_.push_back(std::move(fn)); }
        cv_.notify_one();
    }
    void post_main(std::function<void()> fn) {
        std::lock_guard<std::mutex> l(mm_);
        main_.push_back(std::move(fn));
    }
    // Main thread. Runs everything posted so far (callbacks may post more; those run next call).
    void drain_main() {
        std::deque<std::function<void()>> batch;
        { std::lock_guard<std::mutex> l(mm_); batch.swap(main_); }
        for (auto& f : batch) f();
    }
    bool idle() {
        std::scoped_lock lock(m_, mm_);
        return work_.empty() && active_ == 0 && main_.empty();
    }
    bool has_pending_main() {
        std::lock_guard<std::mutex> l(mm_);
        return !main_.empty();
    }

    // Run work() off-thread, then done(result) on the main thread if `life` is still alive.
    template <class T>
    void async(std::function<T()> work, std::function<void(T)> done, const Lifetime& life) {
        auto tok = life.token();
        submit([this, tok, work = std::move(work), done = std::move(done)]() mutable {
            auto r = std::make_shared<T>(work());
            post_main([tok, done = std::move(done), r]() { if (*tok) done(std::move(*r)); });
        });
    }

private:
    void loop() {
        for (;;) {
            std::function<void()> fn;
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [this] { return stop_ || !work_.empty(); });
                if (stop_) return;
                fn = std::move(work_.front());
                work_.pop_front();
                ++active_;
            }
            fn();
            { std::lock_guard lock(m_); --active_; }
        }
    }
    std::vector<std::thread> threads_;
    std::mutex m_, mm_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> work_, main_;
    size_t active_ = 0;
    bool stop_ = false;
};

}  // namespace util
