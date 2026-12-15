// physrec_inject.exe - starts THPS3.exe / THPS4.exe with the physics recorder (physrec_hook.dll, beside this exe)
// loaded into it at run time (tools/physrec/README.md). The game's files are only read: nothing is written into its
// folder and the exe on disk is never changed - the DLL patches the running process's memory.
//
//   physrec_inject.exe <game exe> [--ini <physrec.ini>] [--wait]
//
// The game starts in its own folder; once its window is up (its start-up done) its main thread is held, the DLL loaded
// by a remote LoadLibraryA, and the thread let go. --ini: the recorder's options (PHYSREC_INI for the DLL; default
// physrec.ini beside the DLL). --wait: wait for the game to end (exit code: the game's). --at-entry: the DLL loaded
// before the game's own code runs (THUG2's reference build makes its window and device before its main loop, and the
// recorder changes how): the process started suspended, its entry point made a jump to itself in memory, the thread
// run until the loader has finished and it spins there, the entry's two bytes put back, the DLL loaded, the thread let
// go.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

std::string own_folder()
{
    char path[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::string folder = path;
    folder.resize(folder.find_last_of("\\/"));
    return folder;
}

int fail(const char* what)
{
    std::fprintf(stderr, "physrec_inject: %s (error %lu)\n", what, GetLastError());
    return 1;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: physrec_inject <game exe> [--ini <physrec.ini>] [--wait]\n");
        return 2;
    }
    std::string exe = argv[1];
    std::string ini;
    bool wait = false;
    bool at_entry = false;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--ini") == 0 && i + 1 < argc) {
            ini = argv[++i];
        } else if (std::strcmp(argv[i], "--wait") == 0) {
            wait = true;
        } else if (std::strcmp(argv[i], "--at-entry") == 0) {
            at_entry = true;
        }
    }
    char full[MAX_PATH] = {};
    GetFullPathNameA(exe.c_str(), MAX_PATH, full, nullptr);
    exe = full;
    std::string folder = exe.substr(0, exe.find_last_of("\\/"));
    const std::string dll = own_folder() + "\\physrec_hook.dll";
    if (GetFileAttributesA(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return fail("physrec_hook.dll isn't beside physrec_inject.exe");
    }
    if (!ini.empty()) {
        GetFullPathNameA(ini.c_str(), MAX_PATH, full, nullptr);
        SetEnvironmentVariableA("PHYSREC_INI", full);
    }
    STARTUPINFOA startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    std::string command = "\"" + exe + "\"";
    if (!CreateProcessA(exe.c_str(), command.data(), nullptr, nullptr, FALSE, at_entry ? CREATE_SUSPENDED : 0, nullptr,
                        folder.c_str(), &startup, &process)) {
        return fail("the game didn't start");
    }
    if (at_entry) {
        // (the entry point from the exe's headers: a 32-bit exe at its preferred base, as the games are)
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS32 nt{};
        FILE* file = std::fopen(exe.c_str(), "rb");
        if (file == nullptr || std::fread(&dos, sizeof(dos), 1, file) != 1 || std::fseek(file, dos.e_lfanew, SEEK_SET) != 0 ||
            std::fread(&nt, sizeof(nt), 1, file) != 1) {
            TerminateProcess(process.hProcess, 1);
            return fail("couldn't read the exe's headers");
        }
        std::fclose(file);
        const uintptr_t entry = nt.OptionalHeader.ImageBase + nt.OptionalHeader.AddressOfEntryPoint;
        unsigned char saved[2] = {};
        const unsigned char spin[2] = {0xEB, 0xFE};
        DWORD old = 0;
        auto* at = reinterpret_cast<void*>(entry);
        if (!ReadProcessMemory(process.hProcess, at, saved, 2, nullptr) ||
            !VirtualProtectEx(process.hProcess, at, 2, PAGE_EXECUTE_READWRITE, &old) ||
            !WriteProcessMemory(process.hProcess, at, spin, 2, nullptr)) {
            TerminateProcess(process.hProcess, 1);
            return fail("couldn't hold the entry point");
        }
        FlushInstructionCache(process.hProcess, at, 2);
        ResumeThread(process.hThread);
        bool spinning = false;
        for (int i = 0; i < 2000 && !spinning; ++i) {
            Sleep(10);
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL;
            SuspendThread(process.hThread);
            spinning = GetThreadContext(process.hThread, &context) != 0 && context.Eip == entry;
            if (!spinning) {
                ResumeThread(process.hThread);
            }
        }
        if (!spinning) {
            TerminateProcess(process.hProcess, 1);
            return fail("the game never reached its entry point");
        }
        WriteProcessMemory(process.hProcess, at, saved, 2, nullptr);
        VirtualProtectEx(process.hProcess, at, 2, old, &old);
        FlushInstructionCache(process.hProcess, at, 2);
    } else {
        // (its start-up done: its window takes input - then its main thread is held while the hooks go in)
        WaitForInputIdle(process.hProcess, 20000);
        SuspendThread(process.hThread);
    }
    const SIZE_T bytes = dll.size() + 1;
    void* remote = VirtualAllocEx(process.hProcess, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote == nullptr || !WriteProcessMemory(process.hProcess, remote, dll.c_str(), bytes, nullptr)) {
        ResumeThread(process.hThread);
        return fail("couldn't write the DLL's path into the game");
    }
    auto* load = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA")));
    HANDLE thread = CreateRemoteThread(process.hProcess, nullptr, 0, load, remote, 0, nullptr);
    if (thread == nullptr) {
        ResumeThread(process.hThread);
        return fail("couldn't start the loader thread");
    }
    WaitForSingleObject(thread, 20000);
    DWORD loaded = 0;
    GetExitCodeThread(thread, &loaded);
    CloseHandle(thread);
    VirtualFreeEx(process.hProcess, remote, 0, MEM_RELEASE);
    ResumeThread(process.hThread);
    std::printf("physrec_inject: %s started (pid %lu), recorder %s\n", exe.c_str(), process.dwProcessId,
                loaded != 0 ? "loaded" : "NOT loaded");
    DWORD code = loaded != 0 ? 0 : 1;
    if (wait) {
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &code);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
}
