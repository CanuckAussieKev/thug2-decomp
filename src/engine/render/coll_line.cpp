// The collision objects' line tests and the hit record they fill.

#include "base/maths/x87.h"
#include "engine/render/coll_line.h"

#include <bit>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <array>
#include <span>
#include <vector>

#include "base/core/enum_ops.h"
#include "base/core/checked_index.h"
#include "base/maths/shape_tests.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "base/core/no_destroy.h"
#include "engine/render/coll_movable.h"
#include "engine/render/coll_obj.h"
#include "engine/render/coll_rw_tree.h"
#include "engine/render/coll_static.h"
#include "engine/render/coll_tests.h"
#include "engine/render/coll_tri.h"
#include "base/core/ints.h"
#include "engine/render/collision_state.h"
namespace render {

constexpr uint32_t kMaxHitThreshold = 0xFF; // farther than this from the geometry: no hit

namespace {

// Set while a caller (0x00410930) wants the farthest hit rather than the nearest.

float get_difference(float a, float b) { return static_cast<float>(maths::X87(a) - b); }

int truncate(maths::X87 value) { return static_cast<int>(static_cast<int64_t>(value)); }

// The rejection threshold of a line test: the line's distance from the geometry's minimum corner times the
// geometry's rejection scale, truncated (to the low 32 bits of the 64-bit conversion, as _ftol).
uint32_t get_threshold(maths::X87 distance, const TriMeshSource* geometry)
{
    return static_cast<uint32_t>(truncate(distance * geometry->rejection_scale()));
}

// NOT ORIGINAL (round PHYS7) - CollisionMaths::kRenderWare's inverse square root (THPS3.exe 0x00558BB0): the
// table of 0x00558D00 - for each of 4096 values from 1 (by 0x1000 in their bits: 2048 in [1, 2) at entries
// 0x800..0xFFF, then 2048 in [2, 4) at 0..0x7FF) the bits of 1 / sqrt(value), less 0x20000000 / 0x1FC00000 (the
// exponent taken off; it is put back from the argument's) - read at the argument's bits + 0x800 (to the nearest
// entry), >> 12; the exponent ((~bits) >> 1) & 0x3FC00000. 0 for 0.
class TableInverseSqrt {
public:
    TableInverseSqrt()
    {
        uint32_t value = 0x3F800000U;
        for (size_t i = 0; i < kHalf; ++i, value += kStep) {
            core::at(table_, kHalf + i) = bits_of(inverse_sqrt(value)) - 0x20000000U;
        }
        for (size_t i = 0; i < kHalf; ++i, value += kStep) {
            core::at(table_, i) = bits_of(inverse_sqrt(value)) - 0x1FC00000U;
        }
    }
    [[nodiscard]] float operator()(float argument) const
    {
        if (argument == 0.0F) {
            return 0.0F;
        }
        const uint32_t bits = bits_of(argument) + 0x800U;
        return float_of(core::at(table_, (bits >> 12U) & 0xFFFU) + ((~bits >> 1U) & 0x3FC00000U));
    }

private:
    static constexpr size_t kHalf = 0x800;
    static constexpr uint32_t kStep = 0x1000;
    static uint32_t bits_of(float f) { return std::bit_cast<uint32_t>(f); }
    static float float_of(uint32_t u) { return std::bit_cast<float>(u); }
    static float inverse_sqrt(uint32_t value) { return static_cast<float>(1.0 / maths::x87fn::sqrt(maths::X87(float_of(value)))); }
    std::array<uint32_t, 2 * kHalf> table_{};
};

CollisionMaths& the_collision_maths()
{
    static CollisionMaths rule = CollisionMaths::kThug2;
    return rule;
}

// A face's three corners (raw vertices).
void get_corners(const TriMeshSource* geometry, uint32_t face, maths::Vec4* v0, maths::Vec4* v1, maths::Vec4* v2)
{
    geometry->read_face_corners(static_cast<int>(face), v0, v1, v2);
}

} // namespace

void set_collision_maths(CollisionMaths rule) { the_collision_maths() = rule; }
CollisionMaths collision_maths() { return the_collision_maths(); }

void make_face_normal_unit(maths::Vec4& normal)
{
    if (the_collision_maths() != CollisionMaths::kRenderWare) { // (kThug1: THUG.exe 0x00403820 sums y, x, z - the same)
        normal.make_unit();
        return;
    }
    // THPS3.exe 0x0051D690 at its x87's 24-bit precision (Direct3D's word, as THUG2's - base/maths/fpu_precision.h):
    // every operation rounded to a float, the squared length summed y, x, z.
    static const TableInverseSqrt inverse_sqrt;
    const float squared = ((normal.y * normal.y) + (normal.x * normal.x)) + (normal.z * normal.z);
    const float scale = inverse_sqrt(squared);
    normal.x = scale * normal.x;
    normal.y = scale * normal.y;
    normal.z = scale * normal.z;
}

namespace {

// NOT ORIGINAL (round PHYS7) - under CollisionMaths::kRenderWare a face's unit normal as THPS3.exe 0x0051D690 made
// it (true; false under kThug2 - the caller's own THUG2 normal then): the edges e1 = v1 - v0, e2 = v2 - v0 rounded to
// floats, the cross product e1 x e2 in floats, made unit by the table.
bool renderware_face_normal(const maths::Vec4& v0, const maths::Vec4& v1, const maths::Vec4& v2, maths::Vec4* out)
{
    if (the_collision_maths() != CollisionMaths::kRenderWare) {
        return false;
    }
    const float e1x = get_difference(v1.x, v0.x);
    const float e1y = get_difference(v1.y, v0.y);
    const float e1z = get_difference(v1.z, v0.z);
    const float e2x = get_difference(v2.x, v0.x);
    const float e2y = get_difference(v2.y, v0.y);
    const float e2z = get_difference(v2.z, v0.z);
    // (each product and difference a float: the x87 at 24 bits)
    *out = {.x = (e2z * e1y) - (e2y * e1z), .y = (e2x * e1z) - (e2z * e1x), .z = (e2y * e1x) - (e2x * e1y), .w = 0.0F};
    make_face_normal_unit(*out);
    return true;
}

} // namespace

// 0x004F8160
CollisionHit* copy_from(CollisionHit& hit, const CollisionHit& other)
{
    hit.normal = other.normal;
    hit.point = other.point;
    hit.face = other.face;
    hit.distance = other.distance;
    hit.ignore_flags_ = other.ignore_flags_;
    hit.require_flags_ = other.require_flags_;
    hit.face_flags_ = other.face_flags_;
    hit.terrain = other.terrain;
    hit.object = other.object;
    hit.object_checksum_ = other.object_checksum_;
    hit.unknown38 = other.unknown38;
    hit.callback = other.callback;
    hit.callback_data_ = other.callback_data_;
    hit.owner = other.owner;
    hit.hit = other.hit;
    hit.face_flag40_ = other.face_flag40_;
    hit.scene = other.scene;
    return &hit;
}

// 0x004131F0
bool report_hit(const maths::Seg& line, HitMesh* object, const FaceHit& face, float distance, CollisionHit* hit)
{
    const bool better = collision_state().want_farthest() ? !(distance < hit->distance) : distance <= hit->distance;
    CollisionHit saved;
    if (!better) {
        copy_from(saved, *hit);
    }
    bool taken = false;
    const FaceFlag flags = object->get_triangle_attrs(static_cast<int>(face.face));
    if (!core::any(flags & hit->ignore_flags_) && !core::any(~flags & hit->require_flags_)) {
        hit->hit = true;
        hit->normal = face.normal;
        hit->point = face.point;
        hit->distance = distance;
        hit->face = face.face;
        hit->face_flags_ = flags;
        hit->terrain = static_cast<uint8_t>(object->get_face_terrain(static_cast<int>(face.face)));
        hit->object = object;
        hit->face_flag40_ = trigger_marker(flags);
        hit->object_checksum_ = object->checksum();
        // the point recomputed along the line
        if (collision_maths() == CollisionMaths::kRenderWare) {
            // (NOT ORIGINAL, round PHYS7: as THPS3.exe's world-line callback 0x004126C0 works it, in floats)
            hit->point.x = ((line.end.x - line.start.x) * distance) + line.start.x;
            hit->point.y = line.start.y + ((line.end.y - line.start.y) * distance);
            hit->point.z = line.start.z + ((line.end.z - line.start.z) * distance);
            hit->point.w = 1.0F;
        } else {
            const maths::X87 dx = maths::X87(line.end.x) - line.start.x;
            const maths::X87 dy = maths::X87(line.end.y) - line.start.y;
            const float dz = get_difference(line.end.z, line.start.z);
            auto px = static_cast<float>(dx * distance);
            auto py = static_cast<float>(dy * distance);
            hit->point.w = 1.0F;
            hit->point.z = static_cast<float>((maths::X87(dz) * distance) + line.start.z);
            hit->point.x = static_cast<float>(maths::X87(px) + line.start.x);
            hit->point.y = static_cast<float>(maths::X87(py) + line.start.y);
        }
        if (hit->callback) {
            hit->callback(hit);
        }
        taken = true;
    }
    if (!better) {
        copy_from(*hit, saved);
        return false;
    }
    return taken;
}

// 0x004137B0 (the face index handed on is left unset by the original - stack garbage; 0 here)
bool HitMovingBox::collide_with_line(const maths::Seg* line, const maths::Vec4* /*direction*/, CollisionHit* hit,
                                     const maths::BBox* /*line_box*/)
{
    maths::Seg local{}; // (its constructor, 0x005902E0, does nothing)
    segment_to_local(line, &local);
    maths::BBox around(local.start);
    around.append_spot(local.end);
    if (!box_.intersects(around)) {
        return false;
    }
    maths::Vec4 point{};
    maths::Vec4 normal{};
    if (!box_.segment_crossing(local, {.hit = &point, .normal = &normal})) {
        return false;
    }
    const float hx = get_difference(point.x, local.start.x);
    const float hy = get_difference(point.y, local.start.y);
    const float hz = get_difference(point.z, local.start.z);
    const float lx = get_difference(local.end.x, local.start.x);
    const float ly = get_difference(local.end.y, local.start.y);
    const float lz = get_difference(local.end.z, local.start.z);
    maths::Vec4 turned{};
    orientation().rotate_vector(turned, point);
    FaceHit face{};
    face.point = {.x = static_cast<float>(maths::X87(turned.x) + anchor_point().x),
                  .y = static_cast<float>(maths::X87(turned.y) + anchor_point().y),
                  .z = static_cast<float>(maths::X87(turned.z) + anchor_point().z),
                  .w = static_cast<float>(maths::X87(turned.w) + anchor_point().w)};
    orientation().rotate_vector(face.normal, normal);
    face.face = 0;
    auto distance = static_cast<float>(
        maths::x87fn::sqrt(((maths::X87(hz) * hz) + (maths::X87(hy) * hy)) + (maths::X87(hx) * hx)) /
        maths::x87fn::sqrt(((maths::X87(lz) * lz) + (maths::X87(ly) * ly)) + (maths::X87(lx) * lx)));
    return report_hit(*line, this, face, distance, hit);
}

// 0x00413B50
bool StaticCollider::collide_with_line(const maths::Seg* line, const maths::Vec4* direction, CollisionHit* hit,
                                       const maths::BBox* line_box)
{
    // the line's distance from the geometry's minimum corner, for the rejection test
    maths::X87 ux = direction->x;
    maths::X87 uy = direction->y;
    float uz = direction->z;
    const maths::X87 length = maths::x87fn::sqrt(((maths::X87(uz) * uz) + (uy * uy)) + (ux * ux));
    if (length > 0.0) {
        const maths::X87 inverse = 1.0 / length;
        ux *= inverse;
        uy *= inverse;
        uz = static_cast<float>(uz * inverse);
    }
    TriMeshSource* geometry = this->geometry();
    const float cx = get_difference(geometry->bounds().min.x, line->start.x);
    const float cy = get_difference(geometry->bounds().min.y, line->start.y);
    const maths::X87 cz_exact = maths::X87(geometry->bounds().min.z) - line->start.z;
    auto cz = static_cast<float>(cz_exact);
    auto along = static_cast<float>(((cz_exact * uz) + (cy * uy)) + (cx * ux));
    auto px = static_cast<float>(ux * along);
    const maths::X87 py = uy * along;
    const maths::X87 pz = maths::X87(uz) * along;
    const float rx = get_difference(cx, px);
    auto ry = static_cast<float>(cy - py);
    const maths::X87 rz = cz - pz;
    const uint32_t threshold = get_threshold(
        maths::x87fn::sqrt(((rz * rz) + (maths::X87(ry) * ry)) + (maths::X87(rx) * rx)), geometry);
    if (threshold > kMaxHitThreshold) {
        return false;
    }

    std::array<uint16_t, kFaceQueryBufferSize> buffer{};
    std::span<const uint16_t> faces;
    // NOT ORIGINAL (round PHYS9) - under CollisionMaths::kRenderWare the faces THPS3's walk of its collision tree tries,
    // in its order (engine/render/coll_rw_tree.h), when the object has its tree; else THUG2's own
    static core::NoDestroy<std::vector<uint16_t>> walked;
    if (collision_maths() == CollisionMaths::kRenderWare &&
        rw_trees::faces_for_line(checksum(), static_cast<uint32_t>(geometry->tri_count()), *line, walked.get())) {
        faces = walked.get();
    } else {
        faces = geometry->get_faces_in_box(line_box, buffer);
    }
    const int count = static_cast<int>(faces.size());
    bool any = false;
    for (uint32_t i = 0; i < ints::as_unsigned(count); ++i) {
        geometry = this->geometry();
        const uint32_t face = core::at(faces, i);
        const uint8_t rejection = geometry->small_faces() ? geometry->face_table().small_rejection(static_cast<int>(face)) : core::at(std::span<const uint8_t>(octets_, geometry->tri_count()), face);
        if (threshold > rejection) {
            continue;
        }
        maths::Vec4 v0{};
        maths::Vec4 v1{};
        maths::Vec4 v2{};
        get_corners(geometry, face, &v0, &v1, &v2);
        float hit_distance = 0.0F;
        if (!ray_hits_triangle(line->start, *direction, v0, v1, v2, &hit_distance)) {
            continue;
        }
        // the normal (v1 - v0) x (v2 - v0), rounded where the original stores
        const maths::X87 e0x = maths::X87(v1.x) - v0.x;
        const float e0y = get_difference(v1.y, v0.y);
        const float e0z = get_difference(v1.z, v0.z);
        const float e1x = get_difference(v2.x, v0.x);
        const float e1y = get_difference(v2.y, v0.y);
        const maths::X87 e1z_exact = maths::X87(v2.z) - v0.z;
        auto e1z = static_cast<float>(e1z_exact);
        FaceHit face_hit{};
        face_hit.normal = {.x = static_cast<float>((e1z_exact * e0y) - (maths::X87(e1y) * e0z)),
                           .y = static_cast<float>((maths::X87(e0z) * e1x) - (e1z * e0x)),
                           .z = static_cast<float>((e1y * e0x) - (maths::X87(e0y) * e1x)),
                           .w = 0.0F};
        face_hit.point = v0;
        face_hit.face = face;
        if (!renderware_face_normal(v0, v1, v2, &face_hit.normal)) { // (not original: round PHYS7)
            face_hit.normal.make_unit();
        }
        if (report_hit(*line, this, face_hit, hit_distance, hit)) {
            any = true;
        }
    }
    return any;
}

// 0x00413FF0
bool CollStaticInstance::collide_with_line(const maths::Seg* line, const maths::Vec4* /*direction*/, CollisionHit* hit,
                                           const maths::BBox* /*line_box*/)
{
    maths::Seg local{}; // (its constructor, 0x005902E0, does nothing)
    line_to_local(line, &local);
    const maths::Vec4 way{.x = get_difference(local.end.x, local.start.x), .y = get_difference(local.end.y, local.start.y),
                          .z = get_difference(local.end.z, local.start.z), .w = get_difference(local.end.w, local.start.w)};
    maths::BBox around(local.start);
    around.append_spot(local.end);
    std::array<uint16_t, kFaceQueryBufferSize> buffer{};
    const std::span<const uint16_t> faces = geometry()->get_faces_in_box(&around, buffer);
    const int count = static_cast<int>(faces.size());
    bool any = false;
    for (uint32_t i = 0; i < ints::as_unsigned(count); ++i) {
        const TriMeshSource* geometry = this->geometry();
        const uint32_t face = core::at(faces, i);
        maths::Vec4 v0{};
        maths::Vec4 v1{};
        maths::Vec4 v2{};
        get_corners(geometry, face, &v0, &v1, &v2);
        float hit_distance = 0.0F;
        if (!ray_hits_triangle(local.start, way, v0, v1, v2, &hit_distance)) {
            continue;
        }
        const maths::X87 e0x = maths::X87(v1.x) - v0.x;
        const maths::X87 e0y = maths::X87(v1.y) - v0.y;
        const maths::X87 e0z = maths::X87(v1.z) - v0.z;
        const float e1x = get_difference(v2.x, v0.x);
        const float e1y = get_difference(v2.y, v0.y);
        const maths::X87 e1z = maths::X87(v2.z) - v0.z;
        FaceHit face_hit{};
        face_hit.face = face;
        auto nx = static_cast<float>((e1z * e0y) - (e1y * e0z));
        auto ny = static_cast<float>((e0z * e1x) - (e1z * e0x));
        const maths::X87 nz_exact = (e1y * e0x) - (e0y * e1x);
        auto nz = static_cast<float>(nz_exact);
        const maths::X87 length =
            maths::x87fn::sqrt(((maths::X87(nx) * nx) + (nz_exact * nz_exact)) + (maths::X87(ny) * ny));
        maths::Vec4 table_unit{};
        if (renderware_face_normal(v0, v1, v2, &table_unit)) { // (not original: round PHYS7)
            nx = table_unit.x;
            ny = table_unit.y;
            nz = table_unit.z;
        } else if (length > 0.0) {
            const maths::X87 inverse = 1.0 / length;
            nx = static_cast<float>(nx * inverse);
            ny = static_cast<float>(ny * inverse);
            nz = static_cast<float>(nz_exact * inverse);
        }
        // the corner scaled and placed, the normal turned
        const maths::Vec4 scaled{.x = static_cast<float>(maths::X87(v0.x) * size_factor().x),
                                 .y = static_cast<float>(maths::X87(v0.y) * size_factor().y),
                                 .z = static_cast<float>(maths::X87(v0.z) * size_factor().z),
                                 .w = static_cast<float>(maths::X87(v0.w) * size_factor().w)};
        basis_frame().carry_point_through(face_hit.point, scaled);
        const auto& rows = basis_frame().row;
        face_hit.normal = {.x = static_cast<float>(((maths::X87(nz) * core::at(rows, 2).x) +
                                                    (maths::X87(ny) * core::at(rows, 1).x)) +
                                                   (maths::X87(nx) * core::at(rows, 0).x)),
                           .y = static_cast<float>(((maths::X87(nx) * core::at(rows, 0).y) +
                                                    (maths::X87(nz) * core::at(rows, 2).y)) +
                                                   (maths::X87(ny) * core::at(rows, 1).y)),
                           .z = static_cast<float>(((maths::X87(nx) * core::at(rows, 0).z) +
                                                    (maths::X87(nz) * core::at(rows, 2).z)) +
                                                   (maths::X87(ny) * core::at(rows, 1).z)),
                           .w = 0.0F};
        if (report_hit(*line, this, face_hit, hit_distance, hit)) {
            any = true;
        }
    }
    return any;
}

// 0x00414460
bool HitMovingTriangles::collide_with_line(const maths::Seg* line, const maths::Vec4* /*direction*/, CollisionHit* hit,
                                           const maths::BBox* /*line_box*/)
{
    maths::Seg local{}; // (its constructor, 0x005902E0, does nothing)
    segment_to_local(line, &local);
    const maths::Vec4 way{.x = get_difference(local.end.x, local.start.x), .y = get_difference(local.end.y, local.start.y),
                          .z = get_difference(local.end.z, local.start.z), .w = get_difference(local.end.w, local.start.w)};
    maths::BBox around(local.start);
    around.append_spot(local.end);
    TriMeshSource* geometry = this->geometry();
    uint32_t threshold = 0;
    if (geometry->small_faces()) {
        maths::Vec4 unit = way;
        unit.make_unit();
        const maths::X87 cx = maths::X87(geometry->bounds().min.x) - local.start.x;
        const maths::X87 cy = maths::X87(geometry->bounds().min.y) - local.start.y;
        const float cz = get_difference(geometry->bounds().min.z, local.start.z);
        const maths::X87 along = ((cx * unit.x) + (maths::X87(cz) * unit.z)) + (cy * unit.y);
        const maths::X87 px = unit.x * along;
        auto py = static_cast<float>(unit.y * along);
        auto pz = static_cast<float>(unit.z * along);
        auto rx = static_cast<float>(cx - px);
        const maths::X87 ry = cy - py;
        const maths::X87 rz = maths::X87(cz) - pz;
        threshold = get_threshold(maths::x87fn::sqrt(((maths::X87(rx) * rx) + (rz * rz)) + (ry * ry)), geometry);
        if (threshold > kMaxHitThreshold) {
            return false;
        }
    }
    std::array<uint16_t, kFaceQueryBufferSize> buffer{};
    const std::span<const uint16_t> faces = geometry->get_faces_in_box(&around, buffer);
    const int count = static_cast<int>(faces.size());
    bool any = false;
    for (uint32_t i = 0; i < ints::as_unsigned(count); ++i) {
        geometry = this->geometry();
        const uint32_t face = core::at(faces, i);
        if (geometry->small_faces() && threshold > geometry->face_table().small_rejection(static_cast<int>(face))) {
            continue;
        }
        maths::Vec4 v0{};
        maths::Vec4 v1{};
        maths::Vec4 v2{};
        get_corners(geometry, face, &v0, &v1, &v2);
        float hit_distance = 0.0F;
        if (!ray_hits_triangle(local.start, way, v0, v1, v2, &hit_distance)) {
            continue;
        }
        const maths::X87 e0x = maths::X87(v1.x) - v0.x;
        const maths::X87 e0y = maths::X87(v1.y) - v0.y;
        const maths::X87 e0z = maths::X87(v1.z) - v0.z;
        const float e1x = get_difference(v2.x, v0.x);
        const float e1y = get_difference(v2.y, v0.y);
        const maths::X87 e1z = maths::X87(v2.z) - v0.z;
        FaceHit face_hit{};
        face_hit.face = face;
        auto nx = static_cast<float>((e1z * e0y) - (e1y * e0z));
        auto ny = static_cast<float>((e0z * e1x) - (e1z * e0x));
        auto nz = static_cast<float>((e1y * e0x) - (e0y * e1x));
        // the length and its inverse rounded to floats; x kept unrounded for the turn
        const maths::X87 length = maths::x87fn::sqrt(((maths::X87(nx) * nx) + (maths::X87(nz) * nz)) +
                                        (maths::X87(ny) * ny));
        maths::X87 unit_x = nx;
        maths::Vec4 table_unit{};
        if (renderware_face_normal(v0, v1, v2, &table_unit)) { // (not original: round PHYS7)
            unit_x = table_unit.x;
            ny = table_unit.y;
            nz = table_unit.z;
        } else if (length > 0.0) {
            auto inverse = static_cast<float>(1.0 / static_cast<float>(length));
            unit_x = maths::X87(nx) * inverse;
            ny = static_cast<float>(maths::X87(ny) * inverse);
            nz = static_cast<float>(maths::X87(nz) * inverse);
        }
        // the corner turned and placed (z rounded before it's placed), the normal turned
        const auto& rows = orientation().row;
        const maths::X87 placed_x =
            ((maths::X87(v0.z) * core::at(rows, 2).x) + (maths::X87(v0.y) * core::at(rows, 1).x)) +
            (maths::X87(v0.x) * core::at(rows, 0).x);
        const maths::X87 placed_y =
            ((maths::X87(v0.z) * core::at(rows, 2).y) + (maths::X87(v0.y) * core::at(rows, 1).y)) +
            (maths::X87(v0.x) * core::at(rows, 0).y);
        auto placed_z = static_cast<float>(
            ((maths::X87(v0.z) * core::at(rows, 2).z) + (maths::X87(v0.y) * core::at(rows, 1).z)) +
            (maths::X87(v0.x) * core::at(rows, 0).z));
        face_hit.point = {.x = static_cast<float>(placed_x + anchor_point().x),
                          .y = static_cast<float>(placed_y + anchor_point().y),
                          .z = static_cast<float>(maths::X87(placed_z) + anchor_point().z),
                          .w = static_cast<float>(maths::X87(v0.w) + anchor_point().w)};
        face_hit.normal = {
            .x = static_cast<float>(
                ((maths::X87(nz) * core::at(rows, 2).x) + (maths::X87(ny) * core::at(rows, 1).x)) +
                (unit_x * core::at(rows, 0).x)),
            .y = static_cast<float>(((unit_x * core::at(rows, 0).y) + (maths::X87(nz) * core::at(rows, 2).y)) +
                                    (maths::X87(ny) * core::at(rows, 1).y)),
            .z = static_cast<float>(((unit_x * core::at(rows, 0).z) + (maths::X87(nz) * core::at(rows, 2).z)) +
                                    (maths::X87(ny) * core::at(rows, 1).z)),
            .w = 0.0F};
        if (report_hit(*line, this, face_hit, hit_distance, hit)) {
            any = true;
        }
    }
    return any;
}

} // namespace render
