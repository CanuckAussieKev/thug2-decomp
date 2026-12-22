// NOT ORIGINAL - the Vulkan Gpu's frames: their command buffers, submissions and fences (vulkan_frames.h).
#include "gpu_vulkan/vulkan_frames.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <source_location>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "engine/gfx/gpu_markers.h"
#include "gpu_vulkan/vulkan_context.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_ring.h"
#include "platform/frame_profile.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

constexpr uint64_t kWatchNanoseconds = 2'000'000'000; // (a wait for a frame's fence logged past this - and on)
constexpr double kNanosecondsPerSecond = 1e9;

// A frame's fence waited for: without end, as the frame needs it, but a wait past kWatchNanoseconds is logged (the
// device not finishing - a hung dispatch, a lost device - says so in the log instead of a silent freeze), again every
// kWatchNanoseconds while it lasts; a failed wait (a lost device) ends it, logged. The wait's result.
VkResult wait_for_frame(VkDevice device, VkFence fence, uint64_t serial)
{
    uint64_t waited = 0;
    for (;;) {
        const VkResult result = vkWaitForFences(device, 1, &fence, VK_TRUE, kWatchNanoseconds);
        if (result == VK_SUCCESS) {
            if (waited != 0) {
                get_log("vulkan: the device finished frame %llu after a wait of more than %.0f s",
                        static_cast<unsigned long long>(serial), static_cast<double>(waited) / kNanosecondsPerSecond);
            }
            return result;
        }
        waited += kWatchNanoseconds;
        if (result != VK_TIMEOUT) {
            get_log("vulkan: waiting for frame %llu on the device failed (VkResult %d) after %.0f s - the device lost?",
                    static_cast<unsigned long long>(serial), static_cast<int>(result),
                    static_cast<double>(waited) / kNanosecondsPerSecond);
            return result;
        }
        get_log("vulkan: frame %llu has waited %.0f s for the device (its work not finished) - still waiting",
                static_cast<unsigned long long>(serial), static_cast<double>(waited) / kNanosecondsPerSecond);
    }
}

bool begin(VkCommandBuffer commands)
{
    const VkCommandBufferBeginInfo info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                        .pNext = nullptr,
                                        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
                                        .pInheritanceInfo = nullptr};
    return vkBeginCommandBuffer(commands, &info) == VK_SUCCESS;
}

// One global barrier: what `from` stages did before, before what `to` stages do after.
void memory_barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkAccessFlags writes, VkPipelineStageFlags to,
                    VkAccessFlags reads)
{
    const VkMemoryBarrier barrier{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .pNext = nullptr, .srcAccessMask = writes, .dstAccessMask = reads};
    vkCmdPipelineBarrier(commands, from, to, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

// What reads vertex, index and uniform data.
constexpr VkPipelineStageFlags kBufferReaders = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr VkAccessFlags kBufferReads =
    VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT;

} // namespace

bool Frames::init(const Context& context, Memory* memory, const Rings& rings)
{
    device_ = context.device();
    queue_ = context.queue();
    queue_family_ = context.queue_family();
    memory_ = memory;
    draws_ = rings.draws;
    staging_ = rings.staging;
    draws_->set_gate(this); // (round SLOT)
    staging_->set_gate(this);
    for (Slot& each : slots_) {
        const VkCommandPoolCreateInfo pool{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                           .pNext = nullptr,
                                           .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
                                           .queueFamilyIndex = context.queue_family()};
        if (vkCreateCommandPool(device_, &pool, nullptr, &each.pool) != VK_SUCCESS) {
            return false;
        }
        std::array<VkCommandBuffer, 2> buffers{};
        const VkCommandBufferAllocateInfo allocate{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                   .pNext = nullptr,
                                                   .commandPool = each.pool,
                                                   .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                                   .commandBufferCount = static_cast<uint32_t>(buffers.size())};
        if (vkAllocateCommandBuffers(device_, &allocate, buffers.data()) != VK_SUCCESS) {
            return false;
        }
        each.uploads = buffers.front();
        each.stream = buffers.back();
        const VkFenceCreateInfo fence{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .pNext = nullptr, .flags = 0};
        const VkSemaphoreCreateInfo semaphore{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = nullptr, .flags = 0};
        if (vkCreateFence(device_, &fence, nullptr, &each.done) != VK_SUCCESS ||
            vkCreateSemaphore(device_, &semaphore, nullptr, &each.acquired) != VK_SUCCESS) {
            return false;
        }
    }
    current_ = 0;
    serial_ = 1;
    completed_ = 0;
    frame_ = 1;
    completed_frame_ = 0;
    core::at(slots_, current_).frame = frame_;
    slot_ready_ = true; // (round SLOT: nothing in flight yet)
    slot_waits_ = SlotWaits{};
    early_places_.clear();
    memory_->set_submission(serial_);
    lost_ = Lost{};
    init_timing(context);
    pass_profile_.init(context, kSlots);
    if (!markers_.init(context, memory)) {
        get_log("vulkan: the GPU crash markers' buffer could not be made - no markers");
    }
    return true;
}

void Frames::mark(const gpu_markers::Mark& mark)
{
    if (markers_.on() && !lost_.lost) {
        markers_.mark(stream(), mark, serial_);
    }
    if (pass_profile_.on() && !lost_.lost) {
        pass_profile_.mark(stream(), current_, mark);
    }
}

void Frames::note_lost(const char* where, VkResult result)
{
    if (result != VK_ERROR_DEVICE_LOST || lost_.lost) {
        return;
    }
    lost_ = {.lost = true, .where = where, .serial = serial_ > 1 ? serial_ - 1 : serial_, .result = result};
}

bool Frames::wait(const Slot& slot)
{
    if (lost_.lost) {
        return false;
    }
    const VkResult result = wait_for_frame(device_, slot.done, slot.submitted);
    if (result == VK_ERROR_DEVICE_LOST) {
        lost_ = {.lost = true, .where = "waiting for a frame's fence", .serial = slot.submitted, .result = result};
    }
    return result == VK_SUCCESS;
}

void Frames::init_timing(const Context& context)
{
    if (!frame_profile::on()) {
        return;
    }
    uint32_t families = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(context.physical_device(), &families, nullptr);
    std::vector<VkQueueFamilyProperties> properties(families);
    vkGetPhysicalDeviceQueueFamilyProperties(context.physical_device(), &families, properties.data());
    VkPhysicalDeviceProperties device{};
    vkGetPhysicalDeviceProperties(context.physical_device(), &device);
    if (context.queue_family() >= families || core::at(properties, context.queue_family()).timestampValidBits == 0 ||
        !(device.limits.timestampPeriod > 0.0F)) {
        return;
    }
    constexpr double kNanosecondsPerMillisecond = 1.0e6;
    tick_ms_ = static_cast<double>(device.limits.timestampPeriod) / kNanosecondsPerMillisecond;
    const VkQueryPoolCreateInfo pool{.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                     .pNext = nullptr,
                                     .flags = 0,
                                     .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                     .queryCount = kSlots * 2,
                                     .pipelineStatistics = 0};
    if (vkCreateQueryPool(device_, &pool, nullptr, &timing_) != VK_SUCCESS) {
        timing_ = VK_NULL_HANDLE;
    }
}

void Frames::read_timing(Slot& slot)
{
    if (!slot.timed) {
        return;
    }
    slot.timed = false;
    const auto index = static_cast<uint32_t>(&slot - slots_.data());
    std::array<uint64_t, 2> stamps{};
    if (vkGetQueryPoolResults(device_, timing_, index * 2, 2, sizeof(stamps), stamps.data(), sizeof(uint64_t),
                              VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
        std::get<1>(stamps) >= std::get<0>(stamps)) {
        static const int kGpu = frame_profile::slot("gpu");
        frame_profile::add_ms(kGpu, static_cast<double>(std::get<1>(stamps) - std::get<0>(stamps)) * tick_ms_);
    }
}

void Frames::shutdown()
{
    if (device_ == nullptr) {
        return;
    }
    vkDeviceWaitIdle(device_);
    markers_.shutdown();
    pass_profile_.shutdown(device_);
    for (Slot& each : slots_) {
        destroy(each.retired);
        if (each.acquired != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_, each.acquired, nullptr);
        }
        if (each.done != VK_NULL_HANDLE) {
            vkDestroyFence(device_, each.done, nullptr);
        }
        if (each.pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, each.pool, nullptr); // (frees its command buffers)
        }
        for (SecondaryPool& secondaries : each.secondaries) { // (round CPU2)
            if (secondaries.pool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(device_, secondaries.pool, nullptr);
            }
        }
        each = Slot{};
    }
    if (timing_ != VK_NULL_HANDLE) {
        vkDestroyQueryPool(device_, timing_, nullptr);
        timing_ = VK_NULL_HANDLE;
    }
    device_ = nullptr;
    queue_ = nullptr;
}

Frames::Slot& Frames::slot() { return core::at(slots_, current_); }

const Frames::Slot& Frames::slot() const { return core::at(slots_, current_); }

bool Frames::stream_begun() const { return slot().stream_begun; }

VkSemaphore Frames::acquire_semaphore(std::source_location where)
{
    slot_needed(where);
    return slot().acquired;
}

uint32_t Frames::slot_index(std::source_location where)
{
    slot_needed(where);
    return current_;
}

void Frames::slot_needed(std::source_location where)
{
    if (!slot_ready_) {
        make_ready(&where);
    }
}

void Frames::wait_for_slot()
{
    if (!slot_ready_) {
        make_ready(nullptr);
    }
}

void Frames::make_ready(const std::source_location* where)
{
    slot_ready_ = true; // (first: what it does below asks for nothing of the slot's, but stays out of the gate)
    Slot& now = slot();
    if (now.pending) {
        const frame_profile::Scope phase("vk_slot_wait"); // ([debug] frame_profile: the frame-latency wait)
        const auto before = std::chrono::steady_clock::now();
        wait(now);
        slot_waits_.seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
        completed_ = std::max(completed_, now.submitted);
        recycle(now);
    }
    // (round GF) the frame the slot held is over - its last submission waited for (or none pending)
    completed_frame_ = std::max(completed_frame_, now.frame);
    now.frame = frame_;
    destroy(now.retired);
    draws_->begin_frame(current_);
    staging_->begin_frame(current_);
    if (where == nullptr) {
        ++slot_waits_.at_start;
        return;
    }
    if (slot_waits_.early++ == 0) {
        slot_waits_.first_early = *where;
    }
    if (slot_check_) {
        early_places_.push_back(*where);
    }
}

Frames::SlotWaits Frames::take_slot_waits()
{
    const SlotWaits taken = slot_waits_;
    slot_waits_ = SlotWaits{};
    return taken;
}

void Frames::add_wait(const Wait& wait)
{
    waits_.push_back(wait.semaphore);
    wait_stages_.push_back(wait.stage);
}

void Frames::add_signal(VkSemaphore semaphore) { signals_.push_back(semaphore); }

VkCommandBuffer Frames::uploads(std::source_location where)
{
    slot_needed(where);
    Slot& now = slot();
    if (!now.uploads_begun) {
        now.uploads_begun = begin(now.uploads);
        // the earlier submissions' reads of what these transfers overwrite, and their copies into the same buffers
        // (images have their own barriers)
        memory_barrier(now.uploads, kBufferReaders | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        markers_.mark(now.uploads, {.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kUploads}, serial_);
    }
    return now.uploads;
}

void Frames::record_deferred()
{
    if (deferred_ != nullptr) {
        Deferred* const work = deferred_;
        deferred_ = nullptr; // (its own recording uses the stream)
        work->waiting_recorded();
    }
}

VkCommandBuffer Frames::stream(std::source_location where)
{
    slot_needed(where);
    if (deferred_ != nullptr && !(held_ && quiet_ > 0)) { // (round CPU2)
        record_deferred();
    }
    Slot& now = slot();
    if (!now.stream_begun) {
        now.stream_begun = begin(now.stream);
        restarted_ = true;
        if (timing_ != VK_NULL_HANDLE && now.stream_begun && !now.timed) {
            const uint32_t first = current_ * 2;
            vkCmdResetQueryPool(now.stream, timing_, first, 2);
            vkCmdWriteTimestamp(now.stream, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timing_, first);
        }
        if (now.stream_begun) {
            markers_.mark(now.stream, {.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kStream},
                          serial_);
            pass_profile_.stream_begun(now.stream, current_); // (round PF)
            pass_profile_.mark(now.stream, current_, {.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kStream});
        }
    }
    return now.stream;
}

VkCommandBuffer Frames::secondary(std::size_t pool, std::source_location where)
{
    slot_needed(where);
    if (pool >= kSecondaryPools || device_ == nullptr) {
        return VK_NULL_HANDLE;
    }
    SecondaryPool& own = core::at(slot().secondaries, pool);
    if (own.pool == VK_NULL_HANDLE) {
        const VkCommandPoolCreateInfo create{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                             .pNext = nullptr,
                                             .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
                                             .queueFamilyIndex = queue_family_};
        if (vkCreateCommandPool(device_, &create, nullptr, &own.pool) != VK_SUCCESS) {
            own.pool = VK_NULL_HANDLE;
            return VK_NULL_HANDLE;
        }
    }
    if (own.used == own.buffers.size()) {
        VkCommandBuffer made = VK_NULL_HANDLE;
        const VkCommandBufferAllocateInfo allocate{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                   .pNext = nullptr,
                                                   .commandPool = own.pool,
                                                   .level = VK_COMMAND_BUFFER_LEVEL_SECONDARY,
                                                   .commandBufferCount = 1};
        if (vkAllocateCommandBuffers(device_, &allocate, &made) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        own.buffers.push_back(made);
    }
    return core::at(own.buffers, own.used++);
}

bool Frames::take_stream_restarted()
{
    const bool was = restarted_;
    restarted_ = false;
    return was;
}

void Frames::retire(const Image& image, std::source_location where)
{
    slot_needed(where);
    slot().retired.images.push_back(image);
}

void Frames::retire(const DeviceBuffer& buffer, std::source_location where)
{
    slot_needed(where);
    slot().retired.buffers.push_back(buffer);
}

void Frames::retire(VkAccelerationStructureKHR structure, const DeviceBuffer& memory, std::source_location where)
{
    slot_needed(where);
    Retired& retired = slot().retired;
    if (structure != VK_NULL_HANDLE) {
        retired.structures.push_back(structure);
    }
    if (memory.buffer != VK_NULL_HANDLE) {
        retired.buffers.push_back(memory);
    }
}

void Frames::retire_micromap(VkMicromapEXT micromap, const DeviceBuffer& memory, std::source_location where)
{
    slot_needed(where);
    Retired& retired = slot().retired;
    if (micromap != VK_NULL_HANDLE) {
        retired.micromaps.push_back(micromap);
    }
    if (memory.buffer != VK_NULL_HANDLE) {
        retired.buffers.push_back(memory);
    }
}

std::size_t Frames::retired_count() const
{
    std::size_t count = 0;
    for (const Slot& each : slots_) {
        count += each.retired.images.size() + each.retired.buffers.size() + each.retired.structures.size() +
                 each.retired.micromaps.size();
    }
    return count;
}

void Frames::destroy(Retired& retired)
{
    for (VkAccelerationStructureKHR structure : retired.structures) { // (before the buffers holding them)
        vkDestroyAccelerationStructureKHR(device_, structure, nullptr);
    }
    retired.structures.clear();
    for (VkMicromapEXT micromap : retired.micromaps) { // (round OM: likewise)
        vkDestroyMicromapEXT(device_, micromap, nullptr);
    }
    retired.micromaps.clear();
    for (Image& image : retired.images) {
        memory_->destroy_image(&image);
    }
    for (DeviceBuffer& buffer : retired.buffers) {
        memory_->destroy_buffer(&buffer);
    }
    retired.images.clear();
    retired.buffers.clear();
}

bool Frames::submit(VkSemaphore acquired, VkSemaphore presented)
{
    slot_needed(std::source_location::current()); // (round SLOT: a frame that used nothing of its slot - early)
    record_deferred(); // (round CPU2: nothing deferred is left out of the submission)
    Slot& now = slot();
    if (lost_.lost) { // (round GD: nothing more submitted - what was recorded is dropped)
        if (now.uploads_begun) {
            vkEndCommandBuffer(now.uploads);
        }
        if (now.stream_begun) {
            vkEndCommandBuffer(now.stream);
        }
        vkResetCommandPool(device_, now.pool, 0);
        now.uploads_begun = false;
        now.stream_begun = false;
        waits_.clear();
        wait_stages_.clear();
        signals_.clear();
        return false;
    }
    std::array<VkCommandBuffer, 2> buffers{};
    uint32_t count = 0;
    if (now.uploads_begun) {
        markers_.mark(now.uploads,
                      {.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kUploads, .end = true}, serial_);
        // the transfers' writes before the stream's reads of the buffers (the images' moves back to their resting
        // layouts are their own barriers)
        memory_barrier(now.uploads, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kBufferReaders,
                       kBufferReads);
        if (vkEndCommandBuffer(now.uploads) != VK_SUCCESS) {
            return false;
        }
        core::at(buffers, count++) = now.uploads;
    }
    if (now.stream_begun || presented != VK_NULL_HANDLE || !signals_.empty()) {
        stream(); // (a present with nothing drawn still waits and signals)
        if (timing_ != VK_NULL_HANDLE && !now.timed) {
            vkCmdWriteTimestamp(now.stream, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timing_, (current_ * 2) + 1);
            now.timed = true;
        }
        markers_.mark(now.stream,
                      {.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kStream, .end = true}, serial_);
        pass_profile_.mark(now.stream, current_,
                          {.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kStream, .end = true});
        if (vkEndCommandBuffer(now.stream) != VK_SUCCESS) {
            return false;
        }
        core::at(buffers, count++) = now.stream;
    }
    now.uploads_begun = false;
    now.stream_begun = false;
    // the present's acquire (at the transfer stage: its copy), then the UI windows' (add_wait)
    std::vector<VkSemaphore> waits;
    std::vector<VkPipelineStageFlags> wait_stages;
    if (acquired != VK_NULL_HANDLE) {
        waits.push_back(acquired);
        wait_stages.push_back(VK_PIPELINE_STAGE_TRANSFER_BIT);
    }
    waits.insert(waits.end(), waits_.begin(), waits_.end());
    wait_stages.insert(wait_stages.end(), wait_stages_.begin(), wait_stages_.end());
    std::vector<VkSemaphore> signals;
    if (presented != VK_NULL_HANDLE) {
        signals.push_back(presented);
    }
    signals.insert(signals.end(), signals_.begin(), signals_.end());
    waits_.clear();
    wait_stages_.clear();
    signals_.clear();
    const VkSubmitInfo info{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                            .pNext = nullptr,
                            .waitSemaphoreCount = static_cast<uint32_t>(waits.size()),
                            .pWaitSemaphores = waits.data(),
                            .pWaitDstStageMask = wait_stages.data(),
                            .commandBufferCount = count,
                            .pCommandBuffers = buffers.data(),
                            .signalSemaphoreCount = static_cast<uint32_t>(signals.size()),
                            .pSignalSemaphores = signals.data()};
    if (vkResetFences(device_, 1, &now.done) != VK_SUCCESS) {
        return false;
    }
    if (const VkResult result = vkQueueSubmit(queue_, 1, &info, now.done); result != VK_SUCCESS) {
        if (result == VK_ERROR_DEVICE_LOST) {
            lost_ = {.lost = true, .where = "vkQueueSubmit", .serial = serial_, .result = result};
            vkResetCommandPool(device_, now.pool, 0);
        }
        return false;
    }
    now.pending = true;
    now.submitted = serial_;
    ++serial_;
    memory_->set_submission(serial_); // (round GF: the crash report's "made / freed in submission N")
    return true;
}

void Frames::recycle(Slot& slot)
{
    read_timing(slot);
    pass_profile_.read({.slot = static_cast<uint32_t>(&slot - slots_.data()), .frame = slot.frame}); // (round PF)
    vkResetCommandPool(device_, slot.pool, 0);
    for (SecondaryPool& secondaries : slot.secondaries) { // (round CPU2)
        if (secondaries.pool != VK_NULL_HANDLE && secondaries.used > 0) {
            vkResetCommandPool(device_, secondaries.pool, 0);
        }
        secondaries.used = 0;
    }
    slot.pending = false;
}

bool Frames::finish()
{
    const bool submitted = submit(VK_NULL_HANDLE, VK_NULL_HANDLE);
    if (const Slot& now = slot(); now.pending) { // (the work just sent watched first: the queue's idle after it)
        wait(now);
    }
    bool idle = false;
    if (!lost_.lost) {
        const VkResult result = vkQueueWaitIdle(queue_);
        note_lost("vkQueueWaitIdle", result);
        idle = result == VK_SUCCESS;
    }
    for (Slot& each : slots_) {
        if (each.pending) {
            wait(each);
            recycle(each);
        }
        // (round GF) the frame being recorded goes on after this: what it retired may still be named by what it captured
        // at its start (the ray tracing scene's TLAS and geometry table hold buffers' and structures' addresses, not
        // recorded commands) - kept until its slot comes round; the other slots' frames are over
        if (&each != &slot()) {
            destroy(each.retired);
        }
    }
    completed_ = serial_ - 1;
    completed_frame_ = frame_ - 1;
    draws_->begin_frame(current_);
    staging_->begin_frame(current_);
    return submitted && idle;
}

bool Frames::end_frame(VkSemaphore acquired, VkSemaphore presented)
{
    const bool submitted = submit(acquired, presented);
    current_ = (current_ + 1) % kSlots;
    ++frame_;
    // (round SLOT) the next slot's previous frame is waited for at the next frame's start (wait_for_slot), or at its
    // first use before that - not here, after this one's submission
    slot_ready_ = false;
    return submitted;
}

} // namespace render::vulkan
