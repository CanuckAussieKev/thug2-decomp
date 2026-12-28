#pragma once

// Following a path of linked nodes (0x00469B00-0x0046AA9F; the original's vtable 0x00647A84 held only its destructor): along each straight segment from
// node to node, round the corners on an arc (when the node's corner distance allows), or blending the heading
// where an arc can't be made; the owner's component 0x0A015E17 picks the next link (at random or the first) and
// is told of each node passed.

#include <array>
#include <cstddef>
#include <cstdint>

#include "engine/memory/mem.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"

namespace objects {

class GameEntity;

class PathFollower : public memory::HeapObject {
public:
    enum class Phase : uint8_t {
        kStart = 0, // the segment set up on the next update
        kStraight = 1, // along the segment
        kArc = 2, // round the corner on the arc
        kBlend = 3, // into the next segment, the heading blended (no arc)
        kDone = 4, // at the end of the path
    };
    static constexpr uint32_t kFlagCorner = 1;   // the corner is cut (cut_ short of the node)
    static constexpr uint32_t kFlagLastNode = 2; // the node has no links: the path ends there
    static constexpr uint32_t kFlagTellNode =
        4; // the node passed is still to be told to the component (half way round)

    // 0x0046A1D0: `owner`, an identity frame, the points at the origin. (0x00469B50, the destructor, does nothing.)
    explicit PathFollower(GameEntity* owner);

    // 0x0046A3F0: start at `position`, heading for the node `node` (or past it, to the first one at least a unit
    // away); the heading set.
    void kickoff(uint32_t node, const maths::Vec4* position);
    // 0x0046A640: `distance` further (times the heading's dot product with `direction`, if given - 1 when that's
    // 0). True at the end of the path.
    bool tick_frame(float distance, const maths::Vec4* direction);
    // 0x0046A1B0: the heading.
    void get_heading(maths::Vec4* out);

    // 0x00469B00: the target node's position, and whether the path ends there.
    void read_node_position();
    // 0x0046A120: on to the next node (a random link, or the first); false if there's none.
    bool get_next_node();
    // 0x00469F60: the position the distance along the segment.
    void refresh_placement();
    // 0x0046A000: whether (and by how much) the corner at the target node is cut; true unless the node has no
    // link to see the corner by.
    bool check_corner();
    // 0x0046A250: the segment's length, the distance along it (with the carry-over), the heading; check_corner.
    // (`by_helper`, NOT ORIGINAL - round TWINTH16: THPS4.exe works this inline in its tick 0x004ABF60 and corner
    // 0x004ABD20, its lengths by its squared-length helper - set_path_lengths_by_helper; the blend's call is its
    // function 0x004AB330, THUG2's sums.)
    bool start_segment(bool by_helper = true);
    // 0x00469B80: the arc round the corner: 0 when the corner isn't cut or the arc would be too tight, 2 when
    // there's no arc to make (no turn, a straight line), 1 when the arc is set (centre, frame, angle, length).
    int compute_arc();
    // 0x0046A320: `distance` round the arc: the frame turned, the position on the arc.
    void arc_step(float distance);
    // 0x0046A550: the corner reached: onto the arc, into a blend, or (no arc) straight on to the next segment.
    void start_corner();

    // The fields other code reads and sets.
    maths::Vec4& at_point() { return at_point_; }
    [[nodiscard]] const maths::Vec4& at_point() const { return at_point_; }
    [[nodiscard]] uint32_t last_node() const { return last_node_; }
    uint32_t& list_link() { return list_link_; }
    [[nodiscard]] uint32_t list_link() const { return list_link_; }
    maths::Vec4& end_point() { return end_point_; }
    [[nodiscard]] const maths::Vec4& end_point() const { return end_point_; }
    void set_corner_distance(float value) { corner_distance_ = value; }
    maths::Vec4& center() { return center_; }
    [[nodiscard]] const maths::Vec4& center() const { return center_; }
    [[nodiscard]] float step() const { return step_; }

    // NOT ORIGINAL (round TWIN17) - the twin's pf= note: after each tick_frame the observer, when one is set, is given
    // the follower, its owner, the phase and distance along before, and the distance asked for (twin_thug1.cpp's
    // counterpart wraps THUG.exe's 0x005107A0 the same way).
    struct TickNote {
        const GameEntity* owner;
        int phase_before;
        float along_before;
        float distance;
        const maths::Vec4* direction;
        int phase_after;
        float along;
        float length;
        const maths::Vec4* at;
        const maths::Vec4* heading;
    };
    using TickObserver = void (*)(const TickNote& note);
    static void set_tick_observer(TickObserver observer);

private:
    bool tick_frame_steps(float distance, const maths::Vec4* direction);

    maths::Vec4 at_point_{}; // +0x04 (offsets: the original's, which has a vtable at +0x00)
    GameEntity* owner_;    // +0x14
    maths::Mat4 tick_{};   // +0x18: rows: from the arc's centre, the arc's axis, the heading (+0x38), -
    uint32_t last_node_{}; // +0x58
    uint32_t list_link_{}; // +0x5C: the node headed for
    uint32_t unknown60_{};
    maths::Vec4 segment_origin_{}; // +0x64: the segment's start
    maths::Vec4 end_point_{};      // +0x74: the node's position
    maths::Vec4 unknown84_{};      // +0x84 (0, 0, 0, 1)
    float corner_distance_{};      // +0x94 (none: 0)
    uint32_t unknown98_{};
    float cut_{};              // +0x9C: how far before the node the corner is left
    float byte_count_{};       // +0xA0: the segment's
    float along_{};            // +0xA4
    uint32_t flag_bits_{};     // +0xA8
    float carry_{};            // +0xAC: the distance past the last segment's end
    maths::Vec4 center_{};     // +0xB0: the arc's centre (the blend's start)
    maths::Vec4 bend_point_{}; // +0xC0: the point on the next segment as far from the node as the cut
    float arc_angle_{};        // +0xD0
    float arc_length_{};       // +0xD4
    float radius_{};           // +0xD8
    Phase cur_phase_{};        // +0xDC (the original's int: the rest is zero)
    std::array<uint8_t, 3> unknowndd_{};
    float step_{};             // +0xE0: the last arc step's angle
};

// NOT ORIGINAL (round TWINTH16) - a ported career's path follower as its game's worked it (career_physics.h
// kPathLengthsXyz / kPathArcRadiusShortFirst; both off: THUG2's 0x00469B00-0x0046AA9F):
// - lengths by helper: THPS4.exe's (0x004AB2F0-0x004AC91D) measures the segment, the distance along it, the arc's four
//   lengths with its squared length 0x00403940 (x, y, z) where THUG2 sums inline (z, y, x / x, z, y), and the distance
//   left to the node in its corner test z, x, y (0x004AB9E6-0x004ABA07);
// - radius short first: the arc's radius (short of the node / the bisector) x the half chord (0x004AB718-0x004AB71C),
//   THUG2's (half chord / bisector) x short of.
void set_path_lengths_by_helper(bool on);
// The same game's follow-leader trail (emitter_object.cpp FollowTrail::fetch_place) measures its segments with that
// helper too (THPS4.exe 0x0049A5D0 at 0x0049A6C3), where THUG2's 0x00468730 sums y, x, z.
bool path_lengths_by_helper();
void set_path_radius_short_first(bool on);
// NOT ORIGINAL (round TWINTH28) - a ported career's path step as its game's (career_physics.h kPathStepDividesByHeading;
// off: THUG2's 0x0046A66B-0x0046A6A1): THPS3.exe's tick 0x00493EA0 divides the distance by the dot of the segment's
// direction and the object's heading (0x00493EC2-0x00493EF6) where THUG2 (and THPS4.exe, 0x004ABF8D-0x004ABFC2)
// multiplies by it - an object facing across its path at the start leaps along it in its first step.
void set_path_step_divides(bool on);
// NOT ORIGINAL (round TWINTH28) - a THPS3 career's corners (career_physics.h kPathCornerCarry): the distance past an
// arc's end (THPS3.exe 0x00493EA0's case 2, 0x004940C4: carry +0xA8 left set for 0x00493220, which adds it to the new segment's
// along) and past a blend's end (case 3, 0x00494389: along less twice the length) carried into the next straight. THUG2
// (0x0046A640: +0xAC zeroed before 0x0046A250) and THPS4 (0x004ABF60) drop it.
void set_path_corner_carry(bool on);

} // namespace objects
