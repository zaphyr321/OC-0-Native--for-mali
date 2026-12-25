#include "runtime_logger.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <csignal>
#include <unistd.h>
#include <dlfcn.h>
#include <ucontext.h>
#include <android/log.h>
#include <sys/sysinfo.h>
namespace octopath0::diag {
static FILE* g_log_fp = nullptr;
static void write_raw(const char* line) {
    if (!g_log_fp) {
        g_log_fp = std::fopen("/sdcard/Octopath0/octopath0_log.txt", "a");
    }
    if (g_log_fp) {
        std::fprintf(g_log_fp, "%s\n", line);
        std::fflush(g_log_fp);
    }
}
void log_msg(const char* tag, const char* fmt, ...) {
    char msg[1024];
    va_list ap; va_start(ap, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    __android_log_print(ANDROID_LOG_INFO, "octopath0", "[%s] %s", tag, msg);
    char line[1152];
    std::snprintf(line, sizeof(line), "[%s] %s", tag, msg);
    write_raw(line);
}
static void crash_signal_handler(int sig, siginfo_t* info, void* uctx) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), "\n=== CRASH: signal %d (%s), addr %p ===", sig, strsignal(sig), info ? info->si_addr : nullptr);
    write_raw(buf);
#if defined(__aarch64__)
    auto* uc = static_cast<ucontext_t*>(uctx);
    if (uc) {
        uintptr_t pc = uc->uc_mcontext.pc;
        uintptr_t lr = uc->uc_mcontext.regs[30];
        Dl_info dli{};
        if (dladdr((void*)pc, &dli) && dli.dli_fname) {
            std::snprintf(buf, sizeof(buf), "pc %s(%s+0x%lx)", dli.dli_fname, dli.dli_sname ? dli.dli_sname : "?", pc - (uintptr_t)dli.dli_fbase);
            write_raw(buf);
        }
        for (int i = 0; i < 28; i += 4) {
            std::snprintf(buf, sizeof(buf), "x%-2d %016llx  x%-2d %016llx  x%-2d %016llx  x%-2d %016llx",
                i, (unsigned long long)uc->uc_mcontext.regs[i],
                i+1, (unsigned long long)uc->uc_mcontext.regs[i+1],
                i+2, (unsigned long long)uc->uc_mcontext.regs[i+2],
                i+3, (unsigned long long)uc->uc_mcontext.regs[i+3]);
            write_raw(buf);
        }
        std::snprintf(buf, sizeof(buf), "fp %016llx  sp %016llx  lr %016llx",
            (unsigned long long)uc->uc_mcontext.regs[29], (unsigned long long)uc->uc_mcontext.sp, (unsigned long long)lr);
        write_raw(buf);
        write_raw("Backtrace (frame pointer chain):");
        uintptr_t* fp = reinterpret_cast<uintptr_t*>(uc->uc_mcontext.regs[29]);
        for (int frame = 0; frame < 16 && fp && ((uintptr_t)fp & 0x7) == 0; ++frame) {
            uintptr_t ret = fp[1];
            if (!ret) break;
            Dl_info fdi{};
            if (dladdr((void*)ret, &fdi) && fdi.dli_fname) {
                std::snprintf(buf, sizeof(buf), "  #%d %s(%s+0x%lx)", frame, fdi.dli_fname, fdi.dli_sname ? fdi.dli_sname : "?", ret - (uintptr_t)fdi.dli_fbase);
            } else {
                std::snprintf(buf, sizeof(buf), "  #%d 0x%lx", frame, ret);
            }
            write_raw(buf);
            fp = reinterpret_cast<uintptr_t*>(fp[0]);
        }
    }
#endif
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}
void init_native_logger() {
    static bool inited = false;
    if (inited) return;
    inited = true;
    struct sigaction sa{};
    sa.sa_sigaction = crash_signal_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGABRT, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
    struct sysinfo si{};
    if (sysinfo(&si) == 0) {
        unsigned long total_mb = (si.totalram * si.mem_unit) / (1024 * 1024);
        log_msg("nvn", "RAM perangkat terdeteksi: %lu MB", total_mb);
    }
}
std::vector<const char*> filter_available_instance_extensions(const std::vector<const char*>& requested) {
    uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> avail(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, avail.data());
    std::vector<const char*> supported;
    for (const char* req : requested) {
        bool found = false;
        for (const auto& ext : avail) {
            if (std::strcmp(req, ext.extensionName) == 0) { found = true; break; }
        }
        if (found) supported.push_back(req);
        else log_msg("nvn", "Skip ekstensi Vulkan tidak didukung Mali: %s", req);
    }
    return supported;
}
__attribute__((constructor)) static void on_nnsdk_load() { init_native_logger(); }
}
