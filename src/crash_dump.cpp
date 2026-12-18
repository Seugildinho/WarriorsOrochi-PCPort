// Despejo de falha (ver crash_dump.h).
#include "crash_dump.h"
#include "ps2_runtime.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
constexpr DWORD kAbortCode = 0xE0000AB7; // our own marker for abort()
std::wstring g_folder;
std::atomic<PS2Runtime *> g_runtime{nullptr};
std::atomic<bool> g_handling{false};
bool g_fullMemory = false;

using MiniDumpWriteDumpFn = BOOL(WINAPI *)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

const char *exceptionName(DWORD code)
{
    switch (code)
    {
    case EXCEPTION_ACCESS_VIOLATION: return "acesso invalido a memoria";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "indice fora do vetor";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "acesso desalinhado";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "divisao por zero (float)";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "divisao por zero (inteiro)";
    case EXCEPTION_INT_OVERFLOW: return "estouro de inteiro";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "instrucao ilegal";
    case EXCEPTION_IN_PAGE_ERROR: return "erro de pagina";
    case EXCEPTION_PRIV_INSTRUCTION: return "instrucao privilegiada";
    case EXCEPTION_STACK_OVERFLOW: return "estouro de pilha";
    case 0xE06D7363: return "excecao C++ nao tratada";
    case 0xC0000409: return "verificacao de seguranca (buffer/abort)";
    case kAbortCode: return "abort() (std::terminate ou assert)";
    default: return "excecao";
    }
}

// Module that holds an address, and the offset inside it (what a debugger needs
// when no symbols are around).
void describeAddress(const void *address, char *out, size_t size)
{
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &module) && module)
    {
        char path[MAX_PATH]{};
        GetModuleFileNameA(module, path, MAX_PATH);
        const char *name = std::strrchr(path, '\\');
        std::snprintf(out, size, "%s+0x%llx", name ? name + 1 : path,
                      static_cast<unsigned long long>(reinterpret_cast<const char *>(address) -
                                                      reinterpret_cast<const char *>(module)));
    }
    else
        std::snprintf(out, size, "0x%p (fora de modulo)", address);
}

void writeFile(const std::wstring &path, const void *data, size_t size)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr);
    CloseHandle(file);
}

// Call stack of the faulting thread, from the x64 unwind tables (no symbols
// needed). tools/crash_symbols.py turns "modulo+deslocamento" into function and
// source line with the build's WarriorsOrochi.pdb.
void appendStack(const CONTEXT *faulting, std::string &text)
{
    if (!faulting)
        return;
    CONTEXT context = *faulting;
    char line[MAX_PATH + 64];
    text += "[Orochi:crash] pilha (use tools/crash_symbols.py para ver funcao e linha):\n";
    for (int frame = 0; frame < 48 && context.Rip; ++frame)
    {
        char where[MAX_PATH + 32]{};
        describeAddress(reinterpret_cast<const void *>(context.Rip), where, sizeof(where));
        std::snprintf(line, sizeof(line), "[Orochi:crash]   #%02d %s\n", frame, where);
        text += line;
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
        if (entry)
        {
            void *handlerData = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, entry, &context, &handlerData, &establisher,
                             nullptr);
        }
        else
        {
            // Leaf function: the return address is on top of the stack.
            if (IsBadReadPtr(reinterpret_cast<const void *>(context.Rsp), sizeof(DWORD64)))
                break;
            context.Rip = *reinterpret_cast<const DWORD64 *>(context.Rsp);
            context.Rsp += sizeof(DWORD64);
        }
    }
}

void appendStackSafe(const CONTEXT *faulting, std::string *text)
{
    __try
    {
        appendStack(faulting, *text);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        text->append("[Orochi:crash]   (pilha interrompida)\n");
    }
}

// Separate function: __try cannot sit in one that destroys C++ objects.
void writeGuestRam(const std::wstring *path, PS2Runtime *runtime)
{
    __try
    {
        writeFile(*path, runtime->memory().getRDRAM(), PS2_RAM_SIZE);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

LONG WINAPI onCrash(EXCEPTION_POINTERS *info)
{
    // One report per crash, even if other threads fault while it is written.
    if (g_handling.exchange(true))
        return EXCEPTION_CONTINUE_SEARCH;

    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t stamp[32]{};
    swprintf(stamp, 32, L"crash-%04u%02u%02u-%02u%02u%02u", now.wYear, now.wMonth, now.wDay, now.wHour,
             now.wMinute, now.wSecond);
    const std::wstring base = g_folder + L"\\" + stamp;

    const EXCEPTION_RECORD *record = info ? info->ExceptionRecord : nullptr;
    const DWORD code = record ? record->ExceptionCode : 0;
    char where[MAX_PATH + 32]{};
    describeAddress(record ? record->ExceptionAddress : nullptr, where, sizeof(where));

    std::string text;
    char line[512];
    std::snprintf(line, sizeof(line), "[Orochi:crash] %s (0x%08lx) em %s, thread %lu\n", exceptionName(code),
                  static_cast<unsigned long>(code), where, static_cast<unsigned long>(GetCurrentThreadId()));
    text += line;
    if (record && code == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2)
    {
        const ULONG_PTR kind = record->ExceptionInformation[0];
        std::snprintf(line, sizeof(line), "[Orochi:crash] %s no endereco 0x%llx\n",
                      kind == 0 ? "leitura" : kind == 1 ? "escrita" : "execucao",
                      static_cast<unsigned long long>(record->ExceptionInformation[1]));
        text += line;
    }

    PS2Runtime *runtime = g_runtime.load();
    if (runtime)
    {
        // Main EE context: the guest function that was running is at pc; ra is
        // its caller. The generated C++ function is FUN_<pc rounded to its start>.
        const R5900Context &cpu = runtime->cpu();
        std::snprintf(line, sizeof(line), "[Orochi:crash] EE pc=0x%08x ra=0x%08x sp=0x%08x\n", cpu.pc,
                      getRegU32(&cpu, 31), getRegU32(&cpu, 29));
        text += line;
        for (int reg = 0; reg < 32; reg += 4)
        {
            std::snprintf(line, sizeof(line), "[Orochi:crash]   r%-2d=0x%08x r%-2d=0x%08x r%-2d=0x%08x r%-2d=0x%08x\n", reg,
                          getRegU32(&cpu, reg), reg + 1, getRegU32(&cpu, reg + 1), reg + 2, getRegU32(&cpu, reg + 2),
                          reg + 3, getRegU32(&cpu, reg + 3));
            text += line;
        }
    }

    appendStackSafe(info ? info->ContextRecord : nullptr, &text);

    // Minidump first: it is the part a debugger opens on the faulting line.
    bool dumped = false;
    if (HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll"))
    {
        if (auto write = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump")))
        {
            HANDLE file = CreateFileW((base + L".dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE)
            {
                MINIDUMP_EXCEPTION_INFORMATION exception{GetCurrentThreadId(), info, FALSE};
                const auto type = static_cast<MINIDUMP_TYPE>(
                    g_fullMemory ? (MiniDumpWithFullMemory | MiniDumpWithHandleData | MiniDumpWithThreadInfo |
                                    MiniDumpWithUnloadedModules)
                                 : (MiniDumpWithDataSegs | MiniDumpWithIndirectlyReferencedMemory |
                                    MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules));
                dumped = write(GetCurrentProcess(), GetCurrentProcessId(), file, type, info ? &exception : nullptr,
                               nullptr, nullptr) != FALSE;
                CloseHandle(file);
            }
        }
    }
    if (runtime && runtime->memory().getRDRAM())
    {
        const std::wstring ram = base + L"-ee.bin";
        writeGuestRam(&ram, runtime);
    }

    std::snprintf(line, sizeof(line), "[Orochi:crash] despejo %ls.%s gravado em data\\\n", stamp,
                  dumped ? "dmp/.txt" : "txt (sem .dmp)");
    text += line;
    writeFile(base + L".txt", text.data(), text.size());
    std::fputs(text.c_str(), stderr);
    std::fflush(stderr);
    std::fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH; // Windows still closes the program as before.
}
// abort() (an uncaught C++ exception on another thread, a failed assert) ends
// the process without passing through the filter: report it the same way.
void onAbort(int)
{
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = kAbortCode;
    record.ExceptionAddress = reinterpret_cast<void *>(context.Rip);
    EXCEPTION_POINTERS pointers{&record, &context};
    onCrash(&pointers);
}
} // namespace

void orochiInstallCrashDump(const std::filesystem::path &folder)
{
    const char *mode = std::getenv("OROCHI_CRASH_DUMP");
    if (mode && std::strcmp(mode, "0") == 0)
        return;
    g_fullMemory = mode && _stricmp(mode, "full") == 0;
    g_folder = std::filesystem::absolute(folder).wstring();
    // Some room for the handler itself when the crash is a stack overflow.
    ULONG reserve = 64 * 1024;
    SetThreadStackGuarantee(&reserve);
    SetUnhandledExceptionFilter(onCrash);
    std::signal(SIGABRT, onAbort);
}

void orochiCrashDumpAttachRuntime(PS2Runtime *runtime)
{
    g_runtime.store(runtime);
}
