#pragma once

// Proximity nodes (THUG's GameObjects::Proxim_*; 0x0046AAC0-0x0046B790): level nodes of class ProximNode that run their
// script when a skater (or a camera / viewer, by the node's type) comes into or leaves their shape - a sphere, a
// box, or a level sector's box or collision - or, with ProximObject, make a composite object of their own for
// each skater inside. And the restart node lists (0x0046B6C0 / 0x0046B790).

#include <cstddef>
#include <cstdint>
#include <array>
#include <span>

#include "base/core/api.h"
#include "base/core/layout_32bit.h"
#include "base/maths/shape_tests.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "base/core/checksums.h"

namespace objects {

class Entity;

// The node's shape (its Shape checksum, 0x22CF0027).
enum class ProximShape : uint8_t {
    kSphere = 0, // within Radius of the node
    kBox = 1, // the sector's box (axis-aligned, in the world)
    kSectorBox = 2, // the sector's box, in the sector's own frame
    kNone = 3, // (never inside)
    kSector = 4, // the sector's collision
};

constexpr std::size_t kProximNodeToSectorOffset = 0x14;
constexpr std::size_t kProximNodeActiveOffset = 0x54;
constexpr std::size_t kProximNodeKindTagOffset = 0x68;
constexpr std::size_t kProximNodeBoxOffset = 0x7C;
constexpr std::size_t kProximNodeOwnScriptOffset = 0xA0;
constexpr std::size_t kProximNodeBytes = 0xA8;
struct ProximNode {
    // 0x0046ABC0: active or not. A node going inactive ends what's inside it: its objects are killed, or (none)
    // its script runs as the exit for each skater it holds. Every skater counts as outside afterwards.
    void change_live(bool active);
    // 0x0046ACF0: the level sector the node's shape comes from (its box, and its world matrix inverted).
    void set_sector(void* sector);
    // 0x0046AD50: whether `point` is in the shape.
    bool is_within(const maths::Vec4* point);
    // 0x0046AEC0: the nearest point of the shape to `point` (on the sphere / the box's surface). A node without
    // a shape (or an unknown one) leaves `out` as the original's stack held it - here, as it was.
    maths::Vec4* nearest_point_on(maths::Vec4* out, const maths::Vec4* point);

    // The fields other code reads and sets.
    uint32_t& label() { return label_; }
    [[nodiscard]] uint32_t label() const { return label_; }
    maths::Vec4& at_point() { return at_point_; }
    [[nodiscard]] const maths::Vec4& at_point() const { return at_point_; }
    [[nodiscard]] const maths::Mat4& to_sector() const { return to_sector_; }
    [[nodiscard]] bool active() const { return active_; }
    void set_active(bool value) { active_ = value; }
    // NOT ORIGINAL (round SCHCRASH) - a node with THPS3's / THPS4's lifecycle (its level node's ProximAlwaysLive flag,
    // which those games' converters write): made with every viewer counted inside it and no script run, and never
    // switched by Kill / Create. In THPS3.exe (0x004952D0 add, 0x00495440 switch, 0x004954E0 update) and THPS4.exe
    // (0x004AF550, 0x004AF630, 0x004AF660) a node starts with its outside mask 0, Kill / Create only set a byte the
    // update never reads, and the update runs the script on the way out for a viewer outside it - so on the first
    // frame for those outside, nothing for those inside. Their levels' scripts rely on it: College's sound killers
    // run `Kill prefix=TRG_Clock_Sounds` from TRG_Clock_SoundsKiller's own script, which THUG2's lifecycle (the
    // node switched off at once, its exit script run synchronously - change_live) turned into an endless recursion.
    [[nodiscard]] bool always_live() const { return always_live_; }
    void set_always_live(bool value) { always_live_ = value; }
    uint32_t& entity_key() { return entity_key_; }
    [[nodiscard]] uint32_t entity_key() const { return entity_key_; }
    uint32_t& entities() { return entities_; }
    [[nodiscard]] uint32_t entities() const { return entities_; }
    uint32_t& get_is_within() { return is_within_; }
    [[nodiscard]] uint32_t get_is_within() const { return is_within_; }
    uint32_t& outside() { return outside_; }
    [[nodiscard]] uint32_t outside() const { return outside_; }
    [[nodiscard]] int kind_tag() const { return kind_tag_; }
    void set_kind_tag(int value) { kind_tag_ = value; }
    [[nodiscard]] ProximShape form() const { return form_; }
    void set_form(ProximShape value) { form_ = value; }
    float& radius() { return radius_; }
    [[nodiscard]] float radius() const { return radius_; }
    void set_reach_sq(float value) { reach_sq_ = value; }
    [[nodiscard]] void* sector() const { return sector_; }
    void assign_sector(void* value) { sector_ = value; }
    maths::BBox& box() { return box_; }
    [[nodiscard]] const maths::BBox& box() const { return box_; }
    uint32_t& own_script() { return own_script_; }
    [[nodiscard]] uint32_t own_script() const { return own_script_; }
    [[nodiscard]] ProximNode* succ() const { return succ_; }
    void set_succ(ProximNode* value) { succ_ = value; }

private:
    uint32_t label_{};        // +0x00
    maths::Vec4 at_point_{};  // +0x04
    maths::Mat4 to_sector_{}; // +0x14: the sector's world matrix, inverted
    bool active_{};           // +0x54
    bool always_live_{};      // +0x55 (NOT ORIGINAL: the original's padding - always_live)
    std::array<uint8_t, 2> unknown56_{};
    uint32_t entity_key_{}; // +0x58: ProximObject nodes: their objects' ids are this + the skater's id
    uint32_t entities_{};   // +0x5C: the skaters (by id) a ProximObject node has an object for
    uint32_t is_within_{};  // +0x60: the skaters whose enter script ran
    uint32_t outside_{};    // +0x64: the update masks outside the shape (bits as proximity_notify's `mask`)
    int kind_tag_{};        // +0x68: what it reacts to (ProximType: 0, 1, 2), proximity_notify's `type`
    ProximShape form_{};    // +0x6C (the original's int: the rest is zero)
    std::array<uint8_t, 3> unknown6d_{};
    float radius_{};        // +0x70
    float reach_sq_{};      // +0x74
    void* sector_{};        // +0x78
    maths::BBox box_;     // +0x7C
    uint32_t unknown9c_{};
    uint32_t own_script_{}; // +0xA0
    ProximNode* succ_{};    // +0xA4
    // The original's layout (checked inside the class: the members are private).
    static void check_layout()
    {
        static_assert(core::layout_32bit(offsetof(ProximNode, to_sector_) == kProximNodeToSectorOffset && offsetof(ProximNode, active_) == kProximNodeActiveOffset &&
                          offsetof(ProximNode, kind_tag_) == kProximNodeKindTagOffset && offsetof(ProximNode, box_) == kProximNodeBoxOffset &&
                          offsetof(ProximNode, own_script_) == kProximNodeOwnScriptOffset && sizeof(ProximNode) == kProximNodeBytes),
                      "layout must match the original");
    }
};

// The node list (0x006F2268 points to it).
struct ProximityRegistry {
    ProximNode* head_;
    bool entering_;  // +4: while a node's script runs: entering (true) or leaving
    bool in_script_; // +5: a node's script is running
};

// 0x0046AAC0: the shape named by `checksum` (sphere for any other).
ProximShape proxim_shape_from_checksum(uint32_t checksum);
// 0x0046AB10: the manager made (no nodes yet; the in-script flag clear).
void proxim_allocate_manager();
// 0x0046AB30: the manager made if there is none, its list emptied.
void nearby_zone_startup();
// 0x0046AB50: every node freed.
void nearby_zone_shutdown();
// 0x0046AB90: the node named `name` (null if none).
THUG2_API ProximNode* proxim_get_node(uint32_t name);
// 0x0046ACB0: the node named `name` made active or not (nothing if there's none).
THUG2_API void proximity_node_enable(checksums::Name node_name, int active);
// 0x0046B1F0: a node for the level node `name`, from its parameters. A plain node starts as holding the skaters
// flagged at +0xBC, ends them (as change_live(false)) and is then made `active` or not.
THUG2_API void nearby_zone_add_node(uint32_t name, bool active);
// 0x0046B400: `object` (a skater: its id picks the bit; or null) at `point` for the nodes of `type`: the nodes
// it entered (in `mask`'s bits of outside_) run their script / make their object, those it left run their
// script / kill their object.
void proximity_notify(uint32_t mask, Entity* object, const maths::Vec4* point, int type);

// 0x0046B680 (not a Ghidra function): whether the node `name` is of class Restart.
bool is_restart_node(uint32_t name);
// 0x0046B6C0: the names of the restart nodes (class Restart) of `type` (any if 0: those whose restart_types
// include it) into `out`, from `start`'s node (after it, when given) on; returns how many.
int get_restart_nodes(uint32_t type, std::span<uint32_t> out, uint32_t start);
// 0x0046B790: restart node `index` (wrapped round the count once it's past it) of `type` - 0 if there's none.
uint32_t get_spawn_node(checksums::Name spawn_type, int index, uint32_t start);

THUG2_API ProximityRegistry* proximity_hub();
} // namespace objects
