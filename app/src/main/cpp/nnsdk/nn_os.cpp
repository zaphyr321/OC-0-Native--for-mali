#include "nn_os.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#include <android/log.h>

namespace octopath0::nn::os {
namespace {

constexpr const char* kLogTag = "Octopath0NNOS";
constexpr size_t kPageSize = 4096u;
constexpr size_t kTwoMiB = 2ULL * 1024ULL * 1024ULL;
constexpr uint64_t kSwitchTickFreqHz = 19200000ULL; // 19.2 MHz CNTFREQ Switch

// Fallback batas bawah VA (4 GiB) bila reservasi 6 GiB gagal pada kernel Android 8 GB RAM
constexpr size_t kFallbackMinAddressRegionBytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;

struct TrackedRegion {
    uintptr_t base = 0;
    size_t    size = 0;
};

std::mutex                 g_va_mutex;
std::vector<TrackedRegion> g_va_regions;
std::atomic<size_t>        g_heap_size{0};
std::atomic<size_t>        g_reserved_va{0};
std::atomic<uintptr_t>     g_memory_heap_base{0};

inline size_t align_up(size_t value, size_t alignment) noexcept {
    return (value + (alignment - 1u)) & ~(alignment - 1u);
}

inline int64_t timespec_to_ns(const struct timespec& ts) noexcept {
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
}

inline struct timespec ns_to_timespec(int64_t ns) noexcept {
    struct timespec ts{};
    if (ns < 0) {
        ns = 0;
    }
    ts.tv_sec  = static_cast<time_t>(ns / 1000000000LL);
    ts.tv_nsec = static_cast<long>(ns % 1000000000LL);
    return ts;
}

} // namespace

// ---------------------------------------------------------------------------
// Manajemen Memori & Batas VA UE 5.4.2 (FMallocBinned3) pada Android 8 GB RAM
// ---------------------------------------------------------------------------

Result SetMemoryHeapSize(size_t size) noexcept {
    const size_t aligned = align_up(size, kTwoMiB);
    const size_t capped  = std::min(aligned, kMaxHeapSizeBytes);

    if (capped != aligned) {
        __android_log_print(
            ANDROID_LOG_WARN,
            kLogTag,
            "SetMemoryHeapSize dipangkas (RAM 8 GB): req=%llu MiB -> cap=%llu MiB",
            static_cast<unsigned long long>(aligned / (1024ULL * 1024ULL)),
            static_cast<unsigned long long>(capped / (1024ULL * 1024ULL))
        );
    }

    const size_t prev_size = g_heap_size.load(std::memory_order_relaxed);
    if (prev_size == 0u && capped > 0u) {
        void* heap = mmap(
            nullptr,
            capped,
            PROT_READ | PROT_WRITE,
            MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
            -1,
            0
        );
        if (heap == MAP_FAILED) {
            __android_log_print(
                ANDROID_LOG_ERROR,
                kLogTag,
                "SetMemoryHeapSize mmap gagal (%llu MiB, errno=%d)",
                static_cast<unsigned long long>(capped / (1024ULL * 1024ULL)),
                errno
            );
            return kResultOutOfMemory;
        }
        g_memory_heap_base.store(reinterpret_cast<uintptr_t>(heap), std::memory_order_relaxed);
    } else if (prev_size > 0u && capped == 0u) {
        const uintptr_t base = g_memory_heap_base.exchange(0u, std::memory_order_relaxed);
        if (base != 0u) {
            munmap(reinterpret_cast<void*>(base), prev_size);
        }
    }

    g_heap_size.store(capped, std::memory_order_relaxed);
    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "SetMemoryHeapSize aktif: %llu MiB (base=0x%llx)",
        static_cast<unsigned long long>(capped / (1024ULL * 1024ULL)),
        static_cast<unsigned long long>(g_memory_heap_base.load(std::memory_order_relaxed))
    );
    return kResultSuccess;
}

Result AllocateAddressRegion(uintptr_t* out_address, size_t size) noexcept {
    if (out_address == nullptr || size == 0u) {
        return kResultInvalidArg;
    }

    const size_t requested = align_up(size, kPageSize);

    std::lock_guard<std::mutex> lock(g_va_mutex);
    const size_t current_va = g_reserved_va.load(std::memory_order_relaxed);

    if (current_va >= kMaxAddressRegionBytes) {
        __android_log_print(
            ANDROID_LOG_ERROR,
            kLogTag,
            "AllocateAddressRegion ditolak: total VA mencapai batas %llu MiB",
            static_cast<unsigned long long>(current_va / (1024ULL * 1024ULL))
        );
        return kResultOutOfMemory;
    }

    // Batasi reservasi tunggal & total pada kisaran 4–6 GiB agar FMallocBinned3
    // UE 5.4.2 tidak mengalami kegagalan mmap pada ruang VA perangkat Android 8 GB RAM.
    const size_t remaining = kMaxAddressRegionBytes - current_va;
    size_t target_size = std::min({requested, kMaxSingleAllocationBytes, remaining});

    void* ptr = MAP_FAILED;
    size_t allocated_size = 0u;

    // Jika reservasi awal gagal, turunkan bertahap hingga batas aman 4 GiB total atau 64 MiB per region
    while (target_size >= kPageSize) {
        ptr = mmap(
            nullptr,
            target_size,
            PROT_NONE,
            MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
            -1,
            0
        );
        if (ptr != MAP_FAILED) {
            allocated_size = target_size;
            break;
        }
        if (current_va + (target_size / 2u) < kFallbackMinAddressRegionBytes &&
            target_size > kFallbackMinAddressRegionBytes) {
            target_size = kFallbackMinAddressRegionBytes - current_va;
        } else if (target_size > 256ULL * 1024ULL * 1024ULL) {
            target_size = align_up(target_size / 2u, kTwoMiB);
        } else {
            break;
        }
    }

    if (ptr == MAP_FAILED || allocated_size == 0u) {
        __android_log_print(
            ANDROID_LOG_ERROR,
            kLogTag,
            "AllocateAddressRegion mmap PROT_NONE gagal (req=%llu MiB, errno=%d)",
            static_cast<unsigned long long>(requested / (1024ULL * 1024ULL)),
            errno
        );
        return kResultOutOfMemory;
    }

    const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    g_va_regions.push_back({addr, allocated_size});
    g_reserved_va.fetch_add(allocated_size, std::memory_order_relaxed);
    *out_address = addr;

    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "AllocateAddressRegion: addr=0x%llx, req=%llu MiB, alloc=%llu MiB, total_va=%llu MiB",
        static_cast<unsigned long long>(addr),
        static_cast<unsigned long long>(requested / (1024ULL * 1024ULL)),
        static_cast<unsigned long long>(allocated_size / (1024ULL * 1024ULL)),
        static_cast<unsigned long long>(g_reserved_va.load(std::memory_order_relaxed) / (1024ULL * 1024ULL))
    );
    return kResultSuccess;
}

void FreeAddressRegion(uintptr_t address, size_t size) noexcept {
    if (address == 0u) {
        return;
    }

    size_t unmap_size = align_up(size, kPageSize);
    {
        std::lock_guard<std::mutex> lock(g_va_mutex);
        auto it = std::find_if(
            g_va_regions.begin(),
            g_va_regions.end(),
            [address](const TrackedRegion& r) { return r.base == address; }
        );
        if (it != g_va_regions.end()) {
            unmap_size = it->size;
            g_va_regions.erase(it);
        }
    }

    if (unmap_size == 0u) {
        return;
    }

    munmap(reinterpret_cast<void*>(address), unmap_size);
    size_t prev = g_reserved_va.load(std::memory_order_relaxed);
    while (prev >= unmap_size && !g_reserved_va.compare_exchange_weak(prev, prev - unmap_size)) {
    }
}

OCTOPATH0_NNSDK_API uintptr_t GetMemoryHeapAddress() noexcept {
    return g_memory_heap_base.load(std::memory_order_relaxed);
}

size_t GetCurrentHeapSize() noexcept {
    return g_heap_size.load(std::memory_order_relaxed);
}

size_t GetReservedAddressSpace() noexcept {
    return g_reserved_va.load(std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// Threading (pthread)
// ---------------------------------------------------------------------------

using ThreadEntryFn = void (*)(void*);

struct ThreadType {
    pthread_t     handle{};
    ThreadEntryFn entry           = nullptr;
    void*         argument        = nullptr;
    void*         stack           = nullptr;
    size_t        stack_size      = 0u;
    int32_t       priority        = 16;
    int32_t       core_number     = 0;
    uint64_t      core_mask       = 0x7u;
    char          name[32]{};
    bool          created         = false;
    bool          started         = false;
    bool          joined          = false;
    bool          start_requested = false;
    pthread_mutex_t start_mutex{};
    pthread_cond_t  start_cond{};
};

static void* thread_trampoline(void* raw) noexcept {
    auto* t = static_cast<ThreadType*>(raw);
    if (t == nullptr) {
        return nullptr;
    }

    // Tunggu sinyal StartThread() sesuai semantik nn::os::CreateThread/StartThread
    pthread_mutex_lock(&t->start_mutex);
    while (!t->start_requested) {
        pthread_cond_wait(&t->start_cond, &t->start_mutex);
    }
    pthread_mutex_unlock(&t->start_mutex);

    if (t->name[0] != '\0') {
        pthread_setname_np(pthread_self(), t->name);
    }

    if (t->entry != nullptr) {
        t->entry(t->argument);
    }
    return nullptr;
}

OCTOPATH0_NNSDK_API Result CreateThread(
    ThreadType*   thread,
    ThreadEntryFn entry,
    void*         argument,
    void*         stack,
    size_t        stack_size,
    int32_t       priority,
    int32_t       ideal_core_number
) noexcept {
    if (thread == nullptr || entry == nullptr) {
        return kResultInvalidArg;
    }

    std::memset(thread, 0, sizeof(*thread));
    thread->entry       = entry;
    thread->argument    = argument;
    thread->stack       = stack;
    thread->stack_size  = std::max<size_t>(stack_size, 64ULL * 1024ULL);
    thread->priority    = priority;
    thread->core_number = ideal_core_number;

    pthread_mutex_init(&thread->start_mutex, nullptr);
    pthread_cond_init(&thread->start_cond, nullptr);

    pthread_attr_t attr{};
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, thread->stack_size);

    const int rc = pthread_create(&thread->handle, &attr, thread_trampoline, thread);
    pthread_attr_destroy(&attr);

    if (rc != 0) {
        pthread_cond_destroy(&thread->start_cond);
        pthread_mutex_destroy(&thread->start_mutex);
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "CreateThread gagal: errno=%d", rc);
        return kResultOutOfMemory;
    }

    thread->created = true;
    return kResultSuccess;
}

OCTOPATH0_NNSDK_API void StartThread(ThreadType* thread) noexcept {
    if (thread == nullptr || !thread->created || thread->started) {
        return;
    }
    pthread_mutex_lock(&thread->start_mutex);
    thread->start_requested = true;
    thread->started         = true;
    pthread_cond_signal(&thread->start_cond);
    pthread_mutex_unlock(&thread->start_mutex);
}

OCTOPATH0_NNSDK_API void WaitThread(ThreadType* thread) noexcept {
    if (thread == nullptr || !thread->created || thread->joined) {
        return;
    }
    // Pastikan thread tidak terjebak menunggu StartThread sebelum join
    if (!thread->started) {
        StartThread(thread);
    }
    pthread_join(thread->handle, nullptr);
    thread->joined = true;
}

OCTOPATH0_NNSDK_API void DestroyThread(ThreadType* thread) noexcept {
    if (thread == nullptr || !thread->created) {
        return;
    }
    if (!thread->joined) {
        WaitThread(thread);
    }
    pthread_cond_destroy(&thread->start_cond);
    pthread_mutex_destroy(&thread->start_mutex);
    thread->created = false;
}

OCTOPATH0_NNSDK_API void SetThreadNamePointer(ThreadType* thread, const char* name) noexcept {
    if (thread == nullptr || name == nullptr) {
        return;
    }
    std::strncpy(thread->name, name, sizeof(thread->name) - 1u);
    thread->name[sizeof(thread->name) - 1u] = '\0';
    if (thread->started && !thread->joined) {
        pthread_setname_np(thread->handle, thread->name);
    }
}

OCTOPATH0_NNSDK_API void SetThreadCoreMask(ThreadType* thread, int32_t ideal_core, uint64_t affinity_mask) noexcept {
    if (thread == nullptr) {
        return;
    }
    thread->core_number = ideal_core;
    thread->core_mask   = affinity_mask;
}

OCTOPATH0_NNSDK_API void SleepThread(int64_t nanoseconds) noexcept {
    if (nanoseconds <= 0) {
        sched_yield();
        return;
    }
    const struct timespec req = ns_to_timespec(nanoseconds);
    struct timespec rem{};
    nanosleep(&req, &rem);
}

OCTOPATH0_NNSDK_API void YieldThread() noexcept {
    sched_yield();
}

// ---------------------------------------------------------------------------
// Mutex (pthread_mutex_t, non-recursive & recursive)
// ---------------------------------------------------------------------------

struct MutexType {
    pthread_mutex_t handle{};
    pthread_t       owner{};
    int32_t         lock_count  = 0;
    bool            recursive   = false;
    bool            initialized = false;
};

OCTOPATH0_NNSDK_API void InitializeMutex(MutexType* mutex, bool recursive, int32_t /*lock_level*/) noexcept {
    if (mutex == nullptr) {
        return;
    }
    std::memset(mutex, 0, sizeof(*mutex));
    pthread_mutexattr_t attr{};
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(
        &attr,
        recursive ? PTHREAD_MUTEX_RECURSIVE : PTHREAD_MUTEX_NORMAL
    );
    pthread_mutex_init(&mutex->handle, &attr);
    pthread_mutexattr_destroy(&attr);
    mutex->recursive   = recursive;
    mutex->initialized = true;
}

OCTOPATH0_NNSDK_API void FinalizeMutex(MutexType* mutex) noexcept {
    if (mutex == nullptr || !mutex->initialized) {
        return;
    }
    pthread_mutex_destroy(&mutex->handle);
    mutex->initialized = false;
    mutex->lock_count  = 0;
}

OCTOPATH0_NNSDK_API void LockMutex(MutexType* mutex) noexcept {
    if (mutex == nullptr || !mutex->initialized) {
        return;
    }
    pthread_mutex_lock(&mutex->handle);
    mutex->owner = pthread_self();
    ++mutex->lock_count;
}

OCTOPATH0_NNSDK_API bool TryLockMutex(MutexType* mutex) noexcept {
    if (mutex == nullptr || !mutex->initialized) {
        return false;
    }
    if (pthread_mutex_trylock(&mutex->handle) == 0) {
        mutex->owner = pthread_self();
        ++mutex->lock_count;
        return true;
    }
    return false;
}

OCTOPATH0_NNSDK_API void UnlockMutex(MutexType* mutex) noexcept {
    if (mutex == nullptr || !mutex->initialized) {
        return;
    }
    if (mutex->lock_count > 0) {
        --mutex->lock_count;
    }
    pthread_mutex_unlock(&mutex->handle);
}

OCTOPATH0_NNSDK_API bool IsMutexLockedByCurrentThread(const MutexType* mutex) noexcept {
    if (mutex == nullptr || !mutex->initialized || mutex->lock_count == 0) {
        return false;
    }
    return pthread_equal(mutex->owner, pthread_self()) != 0;
}

// ---------------------------------------------------------------------------
// Event (AutoClear & ManualClear via pthread_cond_t + CLOCK_MONOTONIC)
// ---------------------------------------------------------------------------

enum EventClearMode : int32_t {
    EventClearMode_ManualClear = 0,
    EventClearMode_AutoClear   = 1,
};

struct EventType {
    pthread_mutex_t mutex{};
    pthread_cond_t  cond{};
    bool            signaled    = false;
    bool            auto_clear  = false;
    bool            initialized = false;
};

OCTOPATH0_NNSDK_API void InitializeEvent(
    EventType*     event,
    bool           initially_signaled,
    EventClearMode clear_mode
) noexcept {
    if (event == nullptr) {
        return;
    }
    std::memset(event, 0, sizeof(*event));
    pthread_mutex_init(&event->mutex, nullptr);

    pthread_condattr_t cattr{};
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_init(&event->cond, &cattr);
    pthread_condattr_destroy(&cattr);

    event->signaled    = initially_signaled;
    event->auto_clear  = (clear_mode == EventClearMode_AutoClear);
    event->initialized = true;
}

OCTOPATH0_NNSDK_API void FinalizeEvent(EventType* event) noexcept {
    if (event == nullptr || !event->initialized) {
        return;
    }
    pthread_cond_destroy(&event->cond);
    pthread_mutex_destroy(&event->mutex);
    event->initialized = false;
}

OCTOPATH0_NNSDK_API void SignalEvent(EventType* event) noexcept {
    if (event == nullptr || !event->initialized) {
        return;
    }
    pthread_mutex_lock(&event->mutex);
    event->signaled = true;
    if (event->auto_clear) {
        pthread_cond_signal(&event->cond);
    } else {
        pthread_cond_broadcast(&event->cond);
    }
    pthread_mutex_unlock(&event->mutex);
}

OCTOPATH0_NNSDK_API void ClearEvent(EventType* event) noexcept {
    if (event == nullptr || !event->initialized) {
        return;
    }
    pthread_mutex_lock(&event->mutex);
    event->signaled = false;
    pthread_mutex_unlock(&event->mutex);
}

OCTOPATH0_NNSDK_API void WaitEvent(EventType* event) noexcept {
    if (event == nullptr || !event->initialized) {
        return;
    }
    pthread_mutex_lock(&event->mutex);
    while (!event->signaled) {
        pthread_cond_wait(&event->cond, &event->mutex);
    }
    if (event->auto_clear) {
        event->signaled = false;
    }
    pthread_mutex_unlock(&event->mutex);
}

OCTOPATH0_NNSDK_API bool TryWaitEvent(EventType* event) noexcept {
    if (event == nullptr || !event->initialized) {
        return false;
    }
    pthread_mutex_lock(&event->mutex);
    const bool ok = event->signaled;
    if (ok && event->auto_clear) {
        event->signaled = false;
    }
    pthread_mutex_unlock(&event->mutex);
    return ok;
}

OCTOPATH0_NNSDK_API bool TimedWaitEvent(EventType* event, int64_t timeout_ns) noexcept {
    if (event == nullptr || !event->initialized) {
        return false;
    }
    if (timeout_ns <= 0) {
        return TryWaitEvent(event);
    }

    struct timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const struct timespec deadline = ns_to_timespec(timespec_to_ns(now) + timeout_ns);

    pthread_mutex_lock(&event->mutex);
    while (!event->signaled) {
        const int rc = pthread_cond_timedwait(&event->cond, &event->mutex, &deadline);
        if (rc == ETIMEDOUT) {
            break;
        }
    }
    const bool ok = event->signaled;
    if (ok && event->auto_clear) {
        event->signaled = false;
    }
    pthread_mutex_unlock(&event->mutex);
    return ok;
}

// ---------------------------------------------------------------------------
// System Tick (19.2 MHz)
// ---------------------------------------------------------------------------

OCTOPATH0_NNSDK_API uint64_t GetSystemTickFrequency() noexcept {
    return kSwitchTickFreqHz;
}

OCTOPATH0_NNSDK_API uint64_t GetSystemTick() noexcept {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const uint64_t ns = static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL
                      + static_cast<uint64_t>(ts.tv_nsec);
    // Konversi ns -> tick 19.2 MHz (ns * 192 / 10000)
    return (ns / 10000ULL) * 192ULL + ((ns % 10000ULL) * 192ULL) / 10000ULL;
}

} // namespace octopath0::nn::os
