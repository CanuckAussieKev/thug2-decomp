// NOT ORIGINAL - thug2_sdk_check.exe (round FIX-SDK): the red team's GameSpy SDK findings (RT-C-03, -04, -11, -12,
// -13, -14, -19, -20 and the SDK side of -02) as offline cases against the patched SDK (cmake/gamespy_sdk.cmake). No
// socket is made and nothing is resolved: each module's source is compiled again with its socket calls renamed to
// in-memory fakes (sdk_check_*.c), and "the servers" are bytes handed to its parsers. Exits 0 when every case holds.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <span>
#include <utility>

#include "tests/no_error_dialogs.h"
#include "tests/sdk_check/sdk_check.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(int ok, const char* what)
{
    ++g_checks;
    if (ok == 0) {
        ++g_failures;
    }
    std::printf("%s %s\n", ok != 0 ? "ok  " : "FAIL", what);
}

} // namespace

// Every module, or those named on the command line (random, gstats, gcd, natneg, ghttp, gp).
int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    std::setvbuf(stdout, nullptr, _IONBF, 0); // (each line out before a case that may end the process)
    const std::span<char*> names(argv + 1, static_cast<size_t>(argc > 1 ? argc - 1 : 0));
    auto wanted = [&](const char* name) {
        return names.empty() || std::ranges::any_of(names, [name](const char* arg) { return std::strcmp(arg, name) == 0; });
    };
    const std::array<std::pair<const char*, void (*)(SdkCheckFn)>, 6> modules = {{{"random", &sdk_check_random},
                                                                                  {"gstats", &sdk_check_gstats},
                                                                                  {"gcd", &sdk_check_gcd},
                                                                                  {"natneg", &sdk_check_natneg},
                                                                                  {"ghttp", &sdk_check_ghttp},
                                                                                  {"gp", &sdk_check_gp}}};
    for (const auto& [name, run] : modules) {
        if (wanted(name)) {
            run(&check);
        }
    }
    std::printf("sdk check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
