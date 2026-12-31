// Work on every function of an image on several threads. What comes out does not depend on how
// many there are: what is done out of order writes only what is its own, and what is put together
// is taken in order, on the thread that asked.
export module okbc.parallel;

import std;

export namespace okbc {

// The threads a translation of `code` bytes of instructions takes: what is asked, else one for a
// small image (a thread costs a few milliseconds, and in a page a worker) and otherwise the
// machine's, at most 8.
unsigned threads_for(unsigned asked, std::uint64_t code) {
    if (asked)
        return std::min(asked, 256u);
    if (code < 512 * 1024)
        return 1;
    return std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
}

// The threads of one translation: the one that made them and those beside it, which wait between
// one piece of work and the next.
class Pool {
public:
    // `threads` in all. A machine, or a page, may give fewer: the work is done by those there are.
    explicit Pool(unsigned threads) {
        for (unsigned t = 1; t < threads; ++t) {
            // The one way the library says that no thread is to be had.
            try {
                beside_.emplace_back([this, t] { serve(t); });
            } catch (const std::system_error&) {
                break;
            }
        }
    }
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    ~Pool() {
        {
            const std::scoped_lock lock{guard_};
            closing_ = true;
        }
        wake_.notify_all();
        for (auto& each : beside_)
            each.join();
    }

    unsigned size() const {
        return static_cast<unsigned>(beside_.size()) + 1;
    }

    // Calls `each(worker, i)` for every i below `count`, in no order. `worker` is below `size()`,
    // and one worker makes one call at a time.
    template <class Each>
    void spread(std::uint32_t count, const Each& each) {
        // Nothing to share out.
        if (size() == 1 || count < 2) {
            for (std::uint32_t i = 0; i < count; ++i)
                each(0u, i);
            return;
        }
        const std::uint32_t run = std::max(1u, count / (size() * 64));
        std::atomic<std::uint32_t> next{0};
        const std::function<void(unsigned)> work = [&](unsigned worker) {
            for (auto first = next.fetch_add(run); first < count; first = next.fetch_add(run))
                for (auto i = first; i < std::min(count, first + run); ++i)
                    each(worker, i);
        };
        start(work);
        work(0);
        finish();
    }

    // Makes `make(i)` for every i below `count` and gives each to `take(i, made)` on the calling
    // thread in the order of i, until it says no. A thread makes one at a time, and at most
    // `kWaiting` results wait to be taken, so that one that takes long does not stop the others
    // at once. False where `take` said no.
    template <class Make, class Take>
    bool in_order(std::uint32_t count, const Make& make, const Take& take) {
        using Made = std::invoke_result_t<const Make&, std::uint32_t>;
        if (size() == 1) {
            for (std::uint32_t i = 0; i < count; ++i)
                if (!take(i, make(i)))
                    return false;
            return true;
        }
        const std::uint32_t window = std::max(size() * 4, kWaiting);
        std::vector<std::optional<Made>> ready(window);
        std::mutex guard;
        std::condition_variable made, taken;
        std::uint32_t next = 0, done = 0;
        bool stop = false;
        const auto room = [&] { return next < count && next < done + window; };
        // With the lock held: the next one made, and left where it is taken from.
        const auto one = [&](std::unique_lock<std::mutex>& lock) {
            const auto i = next++;
            lock.unlock();
            auto result = make(i);
            lock.lock();
            ready[i % window].emplace(std::move(result));
            made.notify_one();
        };
        const std::function<void(unsigned)> work = [&](unsigned) {
            std::unique_lock lock{guard};
            while (true) {
                taken.wait(lock, [&] { return stop || next >= count || room(); });
                if (stop || next >= count)
                    return;
                one(lock);
            }
        };
        start(work);
        bool all = true;
        {
            std::unique_lock lock{guard};
            while (done < count && all) {
                if (auto& slot = ready[done % window]; slot) {
                    auto result = std::move(*slot);
                    slot.reset();
                    lock.unlock();
                    all = take(done, std::move(result));
                    lock.lock();
                    ++done;
                    taken.notify_all();
                } else if (room()) {
                    one(lock);
                } else {
                    made.wait(lock, [&] { return ready[done % window].has_value(); });
                }
            }
            stop = true;
        }
        taken.notify_all();
        finish();
        return all;
    }
private:
    static constexpr std::uint32_t kWaiting = 512;

    void start(const std::function<void(unsigned)>& work) {
        {
            const std::scoped_lock lock{guard_};
            work_ = &work;
            busy_ = static_cast<unsigned>(beside_.size());
            ++turn_;
        }
        wake_.notify_all();
    }
    void finish() {
        std::unique_lock lock{guard_};
        rest_.wait(lock, [this] { return !busy_; });
    }
    void serve(unsigned worker) {
        std::uint64_t seen = 0;
        std::unique_lock lock{guard_};
        while (true) {
            wake_.wait(lock, [&] { return closing_ || turn_ != seen; });
            if (closing_)
                return;
            seen = turn_;
            const auto* work = work_;
            lock.unlock();
            (*work)(worker);
            lock.lock();
            if (!--busy_)
                rest_.notify_one();
        }
    }

    std::vector<std::thread> beside_;
    std::mutex guard_;
    std::condition_variable wake_, rest_;
    const std::function<void(unsigned)>* work_{nullptr};
    std::uint64_t turn_{0};
    unsigned busy_{0};
    bool closing_{false};
};

}  // namespace okbc
