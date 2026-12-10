#pragma once

#include <algorithm>
#include <cstddef>
#include <memory>
#include <thread>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
  #include <pthread.h>
  #define MUON_HAS_PTHREAD 1
#else
  #define MUON_HAS_PTHREAD 0
#endif

namespace muon {

// Default 8 MiB stack size for worker & UCI search threads (prevents macOS 512 KiB stack overflow)
inline constexpr std::size_t DEFAULT_WORKER_STACK_BYTES = 8ULL * 1024ULL * 1024ULL;

// Zero-dependency RAII thread wrapper with explicit stack size configuration and -fno-exceptions/-fno-rtti safety.
class ManagedThread {
public:
    ManagedThread() noexcept = default;

    ~ManagedThread() {
        if (joinable()) {
            join();
        }
    }

    ManagedThread(const ManagedThread&)            = delete;
    ManagedThread& operator=(const ManagedThread&) = delete;

    ManagedThread(ManagedThread&& other) noexcept {
        move_from(other);
    }

    ManagedThread& operator=(ManagedThread&& other) noexcept {
        if (this != &other) {
            if (joinable()) join();
            move_from(other);
        }
        return *this;
    }

    template<typename Fn>
    static ManagedThread spawn(Fn&& fn, std::size_t stackBytes = DEFAULT_WORKER_STACK_BYTES) {
        using Func = std::decay_t<Fn>;
        ManagedThread th;
#if MUON_HAS_PTHREAD
        auto task = std::make_unique<Func>(std::forward<Fn>(fn));
        auto trampoline = +[](void* arg) -> void* {
            std::unique_ptr<Func> owned(static_cast<Func*>(arg));
            (*owned)();
            return nullptr;
        };

        pthread_attr_t attr{};
        const bool hasAttr = (pthread_attr_init(&attr) == 0);
        if (hasAttr) {
#ifdef PTHREAD_STACK_MIN
            const std::size_t minStack    = static_cast<std::size_t>(PTHREAD_STACK_MIN);
            const std::size_t targetStack = std::max(stackBytes, minStack);
#else
            const std::size_t targetStack = stackBytes;
#endif
            (void)pthread_attr_setstacksize(&attr, targetStack);
        }

        Func* rawTask = task.release();
        const int rc = pthread_create(&th.pth_, hasAttr ? &attr : nullptr, trampoline, rawTask);
        if (hasAttr) {
            (void)pthread_attr_destroy(&attr);
        }

        if (rc == 0) {
            th.active_ = true;
            return th;
        }

        // Reclaim task if pthread_create failed and fall back to std::thread
        std::unique_ptr<Func> fallbackOwned(rawTask);
        th.fallback_ = std::thread([owned = std::move(fallbackOwned)]() mutable {
            (*owned)();
        });
        th.usingFallback_ = true;
        th.active_        = true;
        return th;
#else
        (void)stackBytes;
        th.fallback_      = std::thread(std::forward<Fn>(fn));
        th.usingFallback_ = true;
        th.active_        = true;
        return th;
#endif
    }

    bool joinable() const noexcept {
#if MUON_HAS_PTHREAD
        return active_ && (!usingFallback_ || fallback_.joinable());
#else
        return active_ && fallback_.joinable();
#endif
    }

    void join() {
        if (!active_) return;
#if MUON_HAS_PTHREAD
        if (!usingFallback_) {
            (void)pthread_join(pth_, nullptr);
            active_ = false;
            return;
        }
#endif
        if (fallback_.joinable()) {
            fallback_.join();
        }
        active_        = false;
        usingFallback_ = false;
    }

private:
    void move_from(ManagedThread& other) noexcept {
#if MUON_HAS_PTHREAD
        pth_ = other.pth_;
#endif
        fallback_            = std::move(other.fallback_);
        active_              = other.active_;
        usingFallback_       = other.usingFallback_;
        other.active_        = false;
        other.usingFallback_ = false;
    }

#if MUON_HAS_PTHREAD
    pthread_t   pth_{};
#endif
    std::thread fallback_{};
    bool        active_        = false;
    bool        usingFallback_ = false;
};

} // namespace muon
