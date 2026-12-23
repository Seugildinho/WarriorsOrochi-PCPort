// Vigia de escrita na memoria do jogo (ver memory_watch.h).
#include "memory_watch.h"
#include "ps2_runtime.h"
#include "runtime/ps2_memory.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr size_t kWatches = 4u, kFrames = 10u, kWriters = 48u;

struct Watch
{
    std::vector<uint8_t> pattern; // empty: a fixed address
    uint32_t offset = 0u;
    uint32_t place = 0u;   // where the pattern is now
    uint32_t address = 0u; // 0: not found yet
};

// One place that writes there, told apart by the last two return addresses.
struct Writer
{
    std::array<DWORD64, kFrames> stack{};
    uint32_t watch = 0u, pc = 0u, ra = 0u, count = 0u;
    uint64_t value = 0u;
    bool reported = false;
};

PS2Runtime *g_runtime{};
std::array<Watch, kWatches> g_watches;
size_t g_watchCount = 0u;
std::array<Writer, kWriters> g_writers;
std::atomic<size_t> g_writerCount{0u};
std::atomic_flag g_busy = ATOMIC_FLAG_INIT;
std::atomic<uint32_t> g_unlisted{0u};
DWORD g_ownThread = 0;

void walk(CONTEXT context, std::array<DWORD64, kFrames> &stack)
{
    for (size_t frame = 0; frame < kFrames && context.Rip; ++frame)
    {
        stack[frame] = context.Rip;
        DWORD64 imageBase = 0;
        if (PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr))
        {
            void *data = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, entry, &context, &data, &establisher, nullptr);
        }
        else
        {
            context.Rip = *reinterpret_cast<const DWORD64 *>(context.Rsp);
            context.Rsp += 8;
        }
    }
}

// The processor stops right after the instruction that wrote. No allocation and
// no printing here: the writing thread may hold any lock.
LONG CALLBACK onDataBreakpoint(EXCEPTION_POINTERS *info)
{
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || (info->ContextRecord->Dr6 & 0xFu) == 0u)
        return EXCEPTION_CONTINUE_SEARCH;
    const DWORD64 hit = info->ContextRecord->Dr6 & 0xFu;
    info->ContextRecord->Dr6 = 0;
    unsigned long watch = 0;
    _BitScanForward64(&watch, hit);
    std::array<DWORD64, kFrames> stack{};
    walk(*info->ContextRecord, stack);
    while (g_busy.test_and_set(std::memory_order_acquire))
        YieldProcessor();
    const size_t count = g_writerCount.load(std::memory_order_relaxed);
    size_t at = 0;
    while (at < count && !(g_writers[at].watch == watch && g_writers[at].stack[0] == stack[0] && g_writers[at].stack[1] == stack[1] &&
                           g_writers[at].stack[2] == stack[2]))
        ++at;
    if (at < kWriters)
    {
        Writer &writer = g_writers[at];
        if (at == count)
        {
            writer.stack = stack;
            writer.watch = watch;
            writer.pc = g_runtime->cpu().pc;
            writer.ra = getRegU32(&g_runtime->cpu(), 31);
            std::memcpy(&writer.value, g_runtime->memory().getRDRAM() + g_watches[watch].address, 8);
            g_writerCount.store(count + 1u, std::memory_order_release);
        }
        ++writer.count;
    }
    else
        ++g_unlisted;
    g_busy.clear(std::memory_order_release);
    return EXCEPTION_CONTINUE_EXECUTION;
}

// Debug registers belong to each thread: every thread gets them, new ones too.
void armThreads()
{
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return;
    const uint8_t *ram = g_runtime->memory().getRDRAM();
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
    {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == g_ownThread)
            continue;
        const HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
        if (!thread)
            continue;
        if (SuspendThread(thread) != static_cast<DWORD>(-1))
        {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(thread, &context))
            {
                std::array<DWORD64, kWatches> places{};
                DWORD64 control = 0;
                for (size_t i = 0; i < g_watchCount; ++i)
                    if (g_watches[i].address != 0u)
                    {
                        places[i] = reinterpret_cast<DWORD64>(ram + g_watches[i].address);
                        // enabled for this thread; on writes (01); 8 bytes (10)
                        control |= (DWORD64{1} << (2u * i)) | (DWORD64{0b1001} << (16u + 4u * i));
                    }
                if (context.Dr0 != places[0] || context.Dr1 != places[1] || context.Dr2 != places[2] || context.Dr3 != places[3] ||
                    (context.Dr7 & 0xFFFF00FFu) != control)
                {
                    context.Dr0 = places[0];
                    context.Dr1 = places[1];
                    context.Dr2 = places[2];
                    context.Dr3 = places[3];
                    context.Dr6 = 0;
                    context.Dr7 = control;
                    SetThreadContext(thread, &context);
                }
            }
            ResumeThread(thread);
        }
        CloseHandle(thread);
    }
    CloseHandle(snapshot);
}

std::string describe(DWORD64 address)
{
    HMODULE module = nullptr;
    char text[MAX_PATH + 32]{};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(address), &module) && module)
    {
        char path[MAX_PATH]{};
        GetModuleFileNameA(module, path, MAX_PATH);
        const char *name = std::strrchr(path, '\\');
        std::snprintf(text, sizeof(text), "%s+0x%llx", name ? name + 1 : path,
                      static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module)));
    }
    else
        std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(address));
    return text;
}

void locate(Watch &watch, size_t index)
{
    const uint8_t *ram = g_runtime->memory().getRDRAM(), *end = ram + PS2_RAM_SIZE;
    if (watch.address != 0u && std::memcmp(ram + watch.place, watch.pattern.data(), watch.pattern.size()) == 0)
        return;
    const uint8_t *found = std::search(ram + 0x100000, end, std::boyer_moore_horspool_searcher(watch.pattern.begin(), watch.pattern.end()));
    const uint32_t place = static_cast<uint32_t>(found - ram);
    const uint32_t address = found == end || place + watch.offset + 8u > PS2_RAM_SIZE ? 0u : (place + watch.offset) & ~7u;
    if (address != watch.address)
        std::cout << "[Orochi:watch] " << index << ": pattern " << (address ? "at 0x" : "gone, was at 0x") << std::hex
                  << (address ? place : watch.place) << ", watching 0x" << address << std::dec << std::endl;
    watch.place = place;
    watch.address = address;
}

void watchLoop()
{
    g_ownThread = GetCurrentThreadId();
    uint32_t totals = 0u;
    for (unsigned turn = 0;; ++turn)
    {
        for (size_t i = 0; i < g_watchCount; ++i)
            if (!g_watches[i].pattern.empty())
                locate(g_watches[i], i);
        armThreads();
        const size_t count = g_writerCount.load(std::memory_order_acquire);
        for (size_t i = 0; i < count; ++i)
        {
            Writer &writer = g_writers[i];
            if (writer.reported)
                continue;
            writer.reported = true;
            char head[160];
            std::snprintf(head, sizeof(head), "[Orochi:watch] writer %zu of watch %u: value 0x%016llx, EE pc=0x%x ra=0x%x\n", i, writer.watch,
                          static_cast<unsigned long long>(writer.value), writer.pc, writer.ra);
            std::string text = head;
            for (size_t frame = 0; frame < kFrames && writer.stack[frame]; ++frame)
                text += "[Orochi:watch]   #" + std::to_string(frame) + " " + describe(writer.stack[frame]) + "\n";
            std::cout << text << std::flush;
        }
        // Every 10 s, how often each one wrote.
        if (turn % 40u == 39u)
        {
            uint32_t total = g_unlisted.load();
            std::string text = "[Orochi:watch] writes:";
            for (size_t i = 0; i < count; ++i)
            {
                total += g_writers[i].count;
                text += " #" + std::to_string(i) + "=" + std::to_string(g_writers[i].count);
            }
            if (total != totals)
                std::cout << text << std::endl;
            totals = total;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

bool parse(const std::string &text, Watch &watch)
{
    if (text.rfind("find:", 0) != 0)
    {
        watch.address = static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 0)) & 0x1FFFFF8u;
        return watch.address != 0u;
    }
    const size_t plus = text.find('+');
    const std::string bytes = text.substr(5, plus == std::string::npos ? plus : plus - 5);
    for (size_t i = 0; i + 1 < bytes.size(); i += 2)
        watch.pattern.push_back(static_cast<uint8_t>(std::strtoul(bytes.substr(i, 2).c_str(), nullptr, 16)));
    watch.offset = plus == std::string::npos ? 0u : static_cast<uint32_t>(std::strtoul(text.c_str() + plus + 1, nullptr, 0));
    return watch.pattern.size() >= 8u;
}
} // namespace

void installOrochiMemoryWatch(PS2Runtime &runtime)
{
    g_runtime = &runtime;
    const char *value = std::getenv("OROCHI_WATCH");
    if (!value || !*value)
        return;
    const std::string list = value;
    for (size_t start = 0; start < list.size() && g_watchCount < kWatches;)
    {
        const size_t comma = std::min(list.find(',', start), list.size());
        Watch watch;
        if (parse(list.substr(start, comma - start), watch))
            g_watches[g_watchCount++] = std::move(watch);
        start = comma + 1;
    }
    if (g_watchCount == 0u)
        return;
    AddVectoredExceptionHandler(1, onDataBreakpoint);
    std::cout << "[Orochi:watch] watching " << g_watchCount << " place(s) in the game's memory" << std::endl;
    std::thread(watchLoop).detach();
}

void orochiSaveGuestMemory()
{
    static std::atomic<int> saved{0};
    const char *base = std::getenv("OROCHI_GIF_CAPTURE");
    if (!g_runtime || !base || !*base || saved.fetch_add(1) >= 2)
        return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char name[48];
    std::snprintf(name, sizeof(name), "-memoria-%02u%02u%02u.bin", now.wHour, now.wMinute, now.wSecond);
    const std::string path = std::string(base) + name;
    // Copied at once (a few ms), written by another thread: the picture does not stop.
    const uint8_t *ram = g_runtime->memory().getRDRAM();
    std::thread([path, copy = std::vector<uint8_t>(ram, ram + PS2_RAM_SIZE)] {
        if (FILE *file = std::fopen(path.c_str(), "wb"))
        {
            std::fwrite(copy.data(), 1, copy.size(), file);
            std::fclose(file);
        }
    }).detach();
}
