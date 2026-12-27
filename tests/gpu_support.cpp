// SPDX-License-Identifier: MIT
#include "gpu_support.h"
#include <atomic>
#include <mutex>
#include <vector>

std::vector<std::string> log_lines;
std::mutex log_lock;
std::atomic<int> calls[2];
std::atomic<int> processor_seen;

void x360_log(const char *part, const char *format, ...)
{
    char text[2048];
    va_list list;
    va_start(list, format);
    vsnprintf(text, sizeof text, format, list);
    va_end(list);
    std::lock_guard guard(log_lock);
    log_lines.push_back(text);
    if (getenv("VERBOSE")) printf("[%s] %s\n", part, text);
}
void x360_fatal(const char *part, const char *format, ...)
{
    va_list list;
    va_start(list, format);
    printf("[%s] fatal: ", part), vprintf(format, list), printf("\n");
    va_end(list);
    exit(2);
}
bool x360_env(const char *name)
{
    const char *v = getenv(("X360_" + std::string(name)).c_str());
    return v && *v == '1';
}
void guest_thread_create(const char *, int, bool, std::function<void()> body) { std::thread(std::move(body)).detach(); }
void kernel_set_processor(int processor) { processor_seen = processor; }
uint64_t guest_call(uint32_t, std::initializer_list<uint64_t> arguments) { calls[*arguments.begin() & 1]++; return 0; }
void cpu_add_mmio(uint32_t, uint32_t, MmioRead, MmioWrite) {}
bool memory_handle_fault(uint32_t guest_address);

#include <csignal>
static void fault(int, siginfo_t *info, void *)
{
    const uint64_t at = (uint64_t)((uint8_t *)info->si_addr - x360_base);
    if (at < 0x100000000ull && memory_handle_fault((uint32_t)at)) return;
    signal(SIGBUS, SIG_DFL), signal(SIGSEGV, SIG_DFL);
}
void install_fault_handler()
{
    struct sigaction a{};
    a.sa_sigaction = fault, a.sa_flags = SA_SIGINFO;
    sigaction(SIGBUS, &a, nullptr), sigaction(SIGSEGV, &a, nullptr);
}
