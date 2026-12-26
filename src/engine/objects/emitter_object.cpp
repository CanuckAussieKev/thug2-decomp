// Sound emitter nodes and the follow trail (0x004680E0-0x00468AFE). See emitter_object.h.

#include "engine/objects/emitter_object.h"
#include "engine/gfx/engine.h"
#include "engine/gfx/sector.h"

#include <cmath>
#include <cstdint>
#include <new>
#include <gsl/assert>

#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/lists/key_map.h"
#include "base/maths/shape_tests.h"
#include "base/maths/vec4.h"
#include "engine/objects/entity.h"
#include "engine/objects/path_follower.h"
#include "base/maths/x87.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include "base/core/checksums.h"

namespace objects {

namespace {
constexpr int kPathRing = 64;                      // vertices kept in the path ring
constexpr int kLastPathIndex = 63;
constexpr uint32_t kOtherShape = 0x03F1E5A7; // text unknown (the shape that is never inside)
constexpr uint32_t kSphere = 0xAA069978; // Sphere
constexpr uint32_t kBoundingBox = 0xE460ABDE; // BoundingBox

lists::KeyMap*& stored_emitter_table()
{
    static lists::KeyMap* emitter_table{};
    return emitter_table;
}

} // namespace

lists::KeyMap* emitter_table() { return stored_emitter_table(); }

namespace {

constexpr uint32_t kName = 0xA1DC81F9;   // name
constexpr uint32_t kShape = 0x7321A8D6;  // (the shape's parameter; the proximity nodes' type)
constexpr uint32_t kRadius = 0xC48391A5; // radius
constexpr uint32_t kScript = 0x2CA8A299; // (the node's script)


// The level sector named `name` (null if none) and its bounding box (not rewritten yet).
void* look_up_sector(uint32_t name) { return render::engine::look_up_sector(name); }
const maths::BBox* sector_box(void* sector) { return static_cast<render::WorldCell*>(sector)->fetch_bounds(); }

// The node whose item the table's iteration is at (null at the end).
EmitterNode* step_iterator(lists::KeyMap* table)
{
    if (!table->step_iterator() || !table->iter_item()) {
        return nullptr;
    }
    return static_cast<EmitterNode*>(table->iter_item()->value);
}
void start_iteration(lists::KeyMap* table)
{
    table->set_iter_bucket(-1);
    table->set_iter_item(nullptr);
}

constexpr float kTrailSpacingSquared = 1600.0F; // 0x006479F4
constexpr float kFacingWeight = 10.0F;          // 0x00646710

} // namespace

// 0x004680E0
EmitterNode* emitter_get_node(uint32_t name) { return static_cast<EmitterNode*>(stored_emitter_table()->fetch_entry(name)); }

// 0x00468120
bool is_within(EmitterNode& node, const maths::Vec4* point)
{
    const float dx = point->x - node.at_point_.x;
    const float dy = point->y - node.at_point_.y;
    const float dz = point->z - node.at_point_.z;
    switch (node.form_) {
    case objects::EmitterShape::kBox:
        return node.box_.contains_point(*point) != 0;
    case objects::EmitterShape::kSphere: {
        // (summed z, x, then y in the x87's registers; round TWINTH16: rounded as the game thread's x87 rounded them)
        const maths::X87 distance = ((maths::X87(dz) * dz) + (maths::X87(dx) * dx)) + (maths::X87(dy) * dy);
        return distance <= maths::X87(node.reach_sq_);
    }
    case objects::EmitterShape::kOther:
        break;
    }
    return false;
}

// 0x004681A0
maths::Vec4* nearest_point_on(EmitterNode& node, maths::Vec4* out, const maths::Vec4* point)
{
    if (is_within(node, point)) {
        *out = *point;
        return out;
    }
    switch (node.form_) {
    case objects::EmitterShape::kBox: {
        maths::Vec4 closest;
        node.box_.get_closest_surface_point(*point, closest);
        *out = closest;
        break;
    }
    case objects::EmitterShape::kSphere: {
        maths::Vec4 direction = *point - node.at_point_;
        direction.make_unit();
        out->x = (direction.x * node.radius_) + node.at_point_.x;
        out->y = (direction.y * node.radius_) + node.at_point_.y;
        out->z = (direction.z * node.radius_) + node.at_point_.z;
        // (w's product kept in the register before the add, as the original)
        out->w = static_cast<float>((maths::X87(node.radius_) * direction.w) + node.at_point_.w);
        break;
    }
    case objects::EmitterShape::kOther:
        break; // (the original copies its uninitialised locals)
    }
    return out;
}

// 0x004682B0
void emitter_cleanup()
{
    lists::KeyMap* table = stored_emitter_table();
    if (!table) {
        return;
    }
    start_iteration(table);
    for (EmitterNode* node = step_iterator(stored_emitter_table()); node;) {
        EmitterNode* next = step_iterator(stored_emitter_table());
        const uint32_t name = node->label_;
        memory::Hub::dealloc(node);
        stored_emitter_table()->erase_entry(name);
        node = next;
    }
}

// 0x00468340
void emitter_set_active(checksums::Name emitter, int active)
{
    const uint32_t name = emitter.value();
    // (no table: a null write, as the original)
    start_iteration(stored_emitter_table());
    for (EmitterNode* node = step_iterator(stored_emitter_table()); node; node = step_iterator(stored_emitter_table())) {
        if (node->label_ == name) {
            node->active_ = active != 0;
            return;
        }
    }
}

// 0x004683B0
void emitter_init()
{
    if (stored_emitter_table()) {
        emitter_cleanup();
        return;
    }
    void* memory = memory::alloc(sizeof(lists::KeyMap));
    stored_emitter_table() = memory ? memory::construct_in<lists::KeyMap>(memory, 4) : nullptr;
}

// 0x00468450
void emitter_add_node(uint32_t name, bool active)
{
    auto* node = static_cast<EmitterNode*>(memory::alloc_zeroed(sizeof(EmitterNode)));
    if (node) {
        new (&node->box_) maths::BBox();
    }
    Expects(node != nullptr);
    node->label_ = name;
    node->active_ = active;
    node->sector_ = nullptr;
    node->form_ = objects::EmitterShape::kSphere;
    script::Struct* params = level_nodes::fetch_vertex(name, true);
    params->read_hash_value(kName, &node->label_, 0);
    stored_emitter_table()->store_entry(node->label_, node);
    uint32_t shape = 0;
    if (params->read_hash_value(kShape, &shape, 0)) {
        if (shape == kOtherShape) {
            node->form_ = objects::EmitterShape::kOther;
        } else if (shape == kSphere) {
            node->form_ = objects::EmitterShape::kSphere;
        } else {
            node->form_ = shape == kBoundingBox ? objects::EmitterShape::kBox : objects::EmitterShape::kSphere;
        }
    }
    node->sector_ = look_up_sector(node->label_);
    if (node->sector_ && node->form_ == objects::EmitterShape::kBox) {
        node->box_ = *sector_box(node->sector_);
    }
    level_nodes::fetch_place(params, &node->at_point_);
    params->fetch_float(kRadius, &node->radius_, 0);
    node->reach_sq_ = node->radius_ * node->radius_;
    params->read_hash_value(kScript, &node->own_script_, 0);
}

// 0x00468AC0
FollowTrail::FollowTrail()
{
    get_reset();
}

// 0x004685D0
void FollowTrail::get_reset()
{
    num_ = 0;
    head_ = 0;
    entity_key_ = 0;
    aim_point_ = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    reach_ = 0.0F;
    free_facing_ = false;
}

// 0x00468610
void FollowTrail::tick_frame()
{
    auto* object = core::down_cast<GameEntity>(find_object(entity_key_));
    if (!object) {
        return;
    }
    aim_point_ = object->at_point();
    if (num_ == 0) {
        head_ = 0;
        core::at(path_vertices_, 0) = aim_point_;
        num_ = 1;
        return;
    }
    const maths::Vec4& last = core::at(path_vertices_, head_);
    const float dx = last.x - aim_point_.x;
    const float dy = last.y - aim_point_.y;
    const float dz = last.z - aim_point_.z;
    // (summed z, x, then y in the x87's registers - THPS4.exe's 0x0049A4A0 too; round TWINTH16: rounded as the game
    // thread's x87 rounded them, every mode)
    const maths::X87 distance = ((maths::X87(dz) * dz) + (maths::X87(dx) * dx)) + (maths::X87(dy) * dy);
    if (!(distance > maths::X87(kTrailSpacingSquared))) {
        return;
    }
    if (++head_ >= kPathRing) {
        head_ = 0;
    }
    core::at(path_vertices_, head_) = aim_point_;
    if (num_ < kPathRing) {
        ++num_;
    }
}

// 0x00468730
void FollowTrail::fetch_place(maths::Vec4* position, maths::Mat4* matrix)
{
    int left = num_;
    if (left < 1) {
        return;
    }
    // walk back from the object through the trail until the distance is used up (the remainder kept in an x87
    // register, as the original; round TWINTH16: every step rounded as the game thread's x87 rounded it, every mode)
    maths::X87 remaining = reach_;
    maths::Vec4 previous = aim_point_;
    int index = head_;
    float dx = 0.0F;
    float dy = 0.0F;
    float dz = 0.0F;
    float dw = 0.0F;
    float length = 0.0F;
    // (NOT ORIGINAL, round TWINTH16: THPS4.exe's 0x0049A5D0 sums the segment's squares x, y, z by its helper
    // 0x00403940 - path_follower.h path_lengths_by_helper)
    const bool by_helper = path_lengths_by_helper();
    for (;;) {
        const maths::Vec4& point = core::at(path_vertices_, index);
        dx = point.x - previous.x;
        dy = point.y - previous.y;
        dz = point.z - previous.z;
        dw = point.w - previous.w;
        --left;
        const maths::X87 squares = by_helper ? ((maths::X87(dx) * dx) + (maths::X87(dy) * dy)) + (maths::X87(dz) * dz)
                                             : ((maths::X87(dy) * dy) + (maths::X87(dx) * dx)) + (maths::X87(dz) * dz);
        length = static_cast<float>(maths::x87fn::sqrt(squares));
        if (!(remaining > maths::X87(length))) {
            break;
        }
        remaining = remaining - length;
        previous = point;
        if (left == 0) {
            break;
        }
        if (--index < 0) {
            index = kLastPathIndex;
        }
    }
    if (!(length > 0.0F)) {
        return;
    }
    // the unit direction back from that segment's point (times -1 / length), and the point the remaining distance
    // along it
    const maths::X87 scale = maths::X87(-1.0F) / length;
    auto nx = static_cast<float>(scale * dx);
    auto ny = static_cast<float>(scale * dy);
    auto nz = static_cast<float>(scale * dz);
    auto nw = static_cast<float>(scale * dw);
    auto ox = static_cast<float>(remaining * nx);
    auto oy = static_cast<float>(remaining * ny);
    auto oz = static_cast<float>(remaining * nz);
    position->x = previous.x - ox;
    position->y = previous.y - oy;
    position->z = previous.z - oz;
    position->w = static_cast<float>(previous.w - (remaining * nw)); // (then overwritten)
    position->w = 1.0F;

    // the facing: the old front x10 plus the direction (x unrounded before the add, as the original)
    maths::Vec4& front = core::at(matrix->row, 2);
    const float fy = front.y * kFacingWeight;
    const float fz = front.z * kFacingWeight;
    const float fw = front.w * kFacingWeight;
    front.x = static_cast<float>((maths::X87(front.x) * kFacingWeight) + nx);
    front.y = fy + ny;
    front.z = fz + nz;
    front.w = fw + nw;
    if (free_facing_) {
        front.w = 1.0F;
        front.make_unit();
        const maths::Vec4 up = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 1.0F};
        core::at(matrix->row, 0) = maths::cross_vec(up, front);
        core::at(matrix->row, 0).make_unit();
        core::at(matrix->row, 1) = maths::cross_vec(front, core::at(matrix->row, 0));
    } else {
        front.y = 0.0F;
        front.w = 1.0F;
        front.make_unit();
        core::at(matrix->row, 1) = {.x = 0.0F, .y = 1.0F, .z = 0.0F, .w = 1.0F};
        core::at(matrix->row, 0) = maths::cross_vec(core::at(matrix->row, 1), front);
    }
}

} // namespace objects
