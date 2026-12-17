// NOT ORIGINAL (round RESUMELIVE) - clips loaded ahead: see clips_ahead.h.

#include "engine/script/clips_ahead.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>
#include <utility>

#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "engine/assets/resource_registry.h"
#include "engine/ext/extension.h"
#include "engine/file/data_overlay.h"
#include "engine/file/disk_files.h"
#include "engine/file/disk_worker.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "platform/run_log.h"

namespace script::clips_ahead {
namespace {

using Clock = std::chrono::steady_clock;

// A frame's share: how long the clips are loaded for, and how many LoadAnims of the script being noted run.
constexpr std::chrono::microseconds kBudget{1500};
constexpr int kNotesAFrame = 24;

// A file read on the disk worker: what is in it, once `done` is set.
struct FileRead {
    std::string bytes;
    bool found = false;
    bool ours = false; // the data overlay's
    std::atomic<bool> done{false};
};

struct Clip {
    std::string name;
    uint32_t checksum = 0;
    bool use_pip = false;
    std::shared_ptr<FileRead> read;
};

struct Job {
    uint32_t load_script = 0;
    bool use_pip = false;
    std::function<void()> done;
    Script* running = nullptr; // the script, run a share a frame by tick
    bool begun = false;
    uint32_t reference = 0; // its SetReferenceChecksum
    int noted = 0;          // this frame
    std::deque<Clip> clips; // noted, not in yet
    int loaded = 0;
    int missing = 0; // an archive's with no file of their own: left to the load script
    int frames = 0;
    double longest_ms = 0.0;
};

struct State {
    std::deque<Job> jobs;                    // the first is the one under way
    std::unordered_set<uint32_t> complete;   // the load scripts all of whose clips are in
    std::unordered_set<uint32_t> brought;    // the clips' checksums
};

State& state()
{
    static core::NoDestroy<State> instance;
    return instance.get();
}

Job* noting(Context context)
{
    State& s = state();
    const bool noted = !s.jobs.empty() && context && context.script() == s.jobs.front().running;
    return noted ? &s.jobs.front() : nullptr;
}

// The clip's file read on the disk worker, from the first place the game looks for it in that has it.
std::shared_ptr<FileRead> read_ahead(const std::string& name)
{
    namespace overlay = frontend::data_overlay;
    std::array<char, file::kOverlayPathSize> relative{};
    overlay::overlay_name((name + ".xbx").c_str(), relative);
    std::array<const char*, 4> folders{};
    const int count = overlay::search_folders(overlay::anteara_mod(), ext::uses_front_end_overlay(), folders);
    std::vector<std::string> places;
    for (const char* folder : std::span(folders).first(static_cast<std::size_t>(count))) {
        places.push_back(overlay::get_folder() + "\\" + folder + relative.data());
    }
    const std::size_t ours = places.size();
    places.push_back(std::string("Data\\") + relative.data());
    const auto read = std::make_shared<FileRead>();
    fs::run_in_background([read, ours, places = std::move(places)] {
        for (std::size_t i = 0; i < places.size() && !read->found; ++i) {
            read->found = fs::read_text(places.at(i), &read->bytes);
            read->ours = i < ours;
        }
        read->done.store(true, std::memory_order_release);
    });
    return read;
}

void begin(Job& job)
{
    const StructPtr params = make_struct();
    if (job.use_pip) {
        params->put_name_key(checksums::Name{0U}, checksums::hash_from_text("use_pip"));
    }
    job.running = begin_script(job.load_script, params.get());
    job.begun = true;
}

void end(Job& job)
{
    if (job.running != nullptr) {
        end_script(std::exchange(job.running, nullptr));
    }
}

// The job's share of a frame, under what the load script's callers load under: a few of its LoadAnims noted (what else
// it loads - a skeleton - is loaded here and now), then the clips noted loaded.
void work(Job& job)
{
    assets::ResourceRegistry* assets = assets::asset_manager();
    const bool permanent = assets->get_permanent_by_default();
    assets->set_permanent_by_default(true);
    memory::enter_heap_scope(memory::bottom_up_heap());
    if (job.running != nullptr && !step_script(job.running)) {
        end(job);
    }
    const Clock::time_point start = Clock::now();
    while (!job.clips.empty() && job.clips.front().read->done.load(std::memory_order_acquire) &&
           Clock::now() - start < kBudget) {
        const Clip clip = std::move(job.clips.front());
        job.clips.pop_front();
        if (!clip.read->found && clip.use_pip) {
            ++job.missing;
            continue;
        }
        if (clip.read->found ? assets->load_anim_read(clip.name.c_str(), clip.checksum, clip.read->bytes, clip.read->ours)
                             : assets->load_anim(clip.name.c_str(), clip.checksum, 0, false, false)) {
            state().brought.insert(clip.checksum);
            ++job.loaded;
        }
    }
    job.longest_ms = std::max(job.longest_ms, std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    memory::leave_heap_scope();
    assets->set_permanent_by_default(permanent);
}

} // namespace

void bring(uint32_t load_script, bool use_pip, std::function<void()> done)
{
    State& s = state();
    if (load_script == 0U || s.complete.contains(load_script) || listed(load_script)) {
        return;
    }
    Job& job = s.jobs.emplace_back();
    job.load_script = load_script;
    job.use_pip = use_pip;
    job.done = std::move(done);
}

bool take(uint32_t load_script)
{
    State& s = state();
    for (auto job = s.jobs.begin(); job != s.jobs.end(); ++job) {
        if (job->load_script == load_script) {
            end(*job);
            get_log("clips ahead: %s needed now - %d of its clips in", find_checksum_name_or_unknown(load_script), job->loaded);
            s.jobs.erase(job);
            break;
        }
    }
    return s.complete.contains(load_script);
}

void drop_list()
{
    for (Job& job : state().jobs) {
        end(job);
    }
    state().jobs.clear();
}

bool listed(uint32_t load_script)
{
    return std::ranges::any_of(state().jobs, [load_script](const Job& job) { return job.load_script == load_script; });
}

void tick()
{
    State& s = state();
    if (s.jobs.empty()) {
        return;
    }
    Job& job = s.jobs.front();
    if (!job.begun) {
        begin(job);
        if (job.running == nullptr) {
            get_log("clips ahead: ERROR - %s isn't a script to run", find_checksum_name_or_unknown(job.load_script));
            s.jobs.pop_front();
        }
        return;
    }
    ++job.frames;
    job.noted = 0;
    work(job);
    if (!job.clips.empty() || job.running != nullptr) {
        return;
    }
    get_log("clips ahead: %s - %d clips in over %d frames, the longest share %.1f ms",
            find_checksum_name_or_unknown(job.load_script), job.loaded, job.frames, job.longest_ms);
    const bool all = job.missing == 0;
    if (all) {
        s.complete.insert(job.load_script);
    }
    const std::function<void()> done = std::move(job.done);
    s.jobs.pop_front();
    if (all && done) {
        done();
    }
}

bool note_clip(Context context, const char* name, uint32_t desc, bool use_pip)
{
    Job* job = noting(context);
    if (job == nullptr) {
        return false;
    }
    if (name != nullptr) {
        const uint32_t checksum = desc != 0U ? desc + job->reference : checksums::hash_from_text(name);
        if (!assets::asset_manager()->asset_exists(checksum)) {
            job->clips.push_back(Clip{.name = name, .checksum = checksum, .use_pip = use_pip, .read = read_ahead(name)});
        }
    }
    if (++job->noted >= kNotesAFrame) {
        context.get_stall(1);
    }
    return true;
}

bool note_reference(Context context, uint32_t checksum)
{
    Job* job = noting(context);
    if (job == nullptr) {
        return false;
    }
    job->reference = checksum;
    return true;
}

bool brought(uint32_t checksum) { return state().brought.contains(checksum); }

} // namespace script::clips_ahead
