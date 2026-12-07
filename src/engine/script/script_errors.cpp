// NOT ORIGINAL - script errors the original crashes on, logged (script_errors.h).
#include "engine/script/script_errors.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/script/names.h"
#include "platform/run_log.h"

namespace script {

namespace {

constexpr size_t kLoggedPairs = 64;

struct ErrorLog {
    std::mutex lock;
    std::vector<std::pair<uint32_t, uint32_t>> logged; // [script, subject]
};

ErrorLog& error_log()
{
    static core::NoDestroy<ErrorLog> log;
    return log.get();
}

} // namespace

std::string name_text(uint32_t checksum)
{
    if (const char* name = look_up_hash_name(checksum)) {
        return name;
    }
    return text::format("0x%08X", checksum);
}

void report_script_error(uint32_t script, uint32_t subject, const std::string& what)
{
    ErrorLog& log = error_log();
    {
        const std::scoped_lock hold(log.lock);
        for (const auto& pair : log.logged) {
            if (pair.first == script && pair.second == subject) {
                return;
            }
        }
        if (log.logged.size() >= kLoggedPairs) {
            return;
        }
        log.logged.emplace_back(script, subject);
    }
    get_log("script error: %s: %s - skipped (the original crashes here)", name_text(script).c_str(), what.c_str());
}

} // namespace script
