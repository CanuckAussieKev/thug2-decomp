#include "engine/render/coll_rw_tree.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <span>
#include <utility>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"

// NOT ORIGINAL (round PHYS9) - see the header.
namespace render::rw_trees {

namespace {

constexpr uint32_t kVersion = 1;
constexpr uint8_t kLeaf = 1;     // a child's kind: a leaf (2: a node)
constexpr int kAxisStride = 4;   // a node's axis is the byte offset of its coordinate: 0 x, 4 y, 8 z
constexpr size_t kMostPending = 64; // (THPS3's stack holds 32 - the deepest tree of its levels is far shallower)

struct Node {
    uint16_t axis;
    uint8_t left_kind;
    uint8_t right_kind;
    uint16_t left;
    uint16_t right;
    float left_value;  // the left child's highest value on the axis
    float right_value; // the right child's lowest
};

struct Leaf {
    uint16_t start;
    uint16_t count;
};

struct Tree {
    uint32_t face_count = 0;
    std::vector<Node> nodes;
    std::vector<Leaf> leaves;
    std::vector<uint16_t> faces;
};

struct Registry {
    // by scene, by the collision object's checksum
    std::map<const void*, std::map<uint32_t, Tree>> scenes;
};

Registry& registry()
{
    static core::NoDestroy<Registry> state;
    return state.get();
}

// (a reader that refuses to go past the end)
class Reader {
public:
    explicit Reader(std::span<const uint8_t> data) : data_(data) {}
    template <typename T> bool get(T* out)
    {
        if (data_.size() - at_ < sizeof(T)) {
            return false;
        }
        std::memcpy(out, data_.subspan(at_, sizeof(T)).data(), sizeof(T));
        at_ += sizeof(T);
        return true;
    }

private:
    std::span<const uint8_t> data_;
    size_t at_ = 0;
};

bool read_tree(Reader& r, uint32_t* checksum, Tree* tree)
{
    uint32_t nodes = 0;
    uint32_t leaves = 0;
    uint32_t faces = 0;
    if (!r.get(checksum) || !r.get(&tree->face_count) || !r.get(&nodes) || !r.get(&leaves) || !r.get(&faces) ||
        leaves != nodes + 1) {
        return false;
    }
    tree->nodes.resize(nodes);
    for (Node& n : tree->nodes) {
        if (!r.get(&n.axis) || !r.get(&n.left_kind) || !r.get(&n.right_kind) || !r.get(&n.left) || !r.get(&n.right) ||
            !r.get(&n.left_value) || !r.get(&n.right_value)) {
            return false;
        }
        const auto fits = [&](uint8_t kind, uint16_t child) {
            return kind == kLeaf ? child < leaves : child < nodes;
        };
        if ((n.axis != 0 && n.axis != kAxisStride && n.axis != 2 * kAxisStride) || !fits(n.left_kind, n.left) ||
            !fits(n.right_kind, n.right)) {
            return false;
        }
    }
    tree->leaves.resize(leaves);
    for (Leaf& l : tree->leaves) {
        if (!r.get(&l.start) || !r.get(&l.count) || static_cast<uint32_t>(l.start) + l.count > faces) {
            return false;
        }
    }
    tree->faces.resize(faces);
    for (uint16_t& f : tree->faces) {
        if (!r.get(&f) || f >= tree->face_count) {
            return false;
        }
    }
    return true;
}

using Point = std::array<float, 3>;

struct Pending {
    uint8_t kind;
    uint16_t index;
    Point start;
    Point end;
};

// (a float's sign bit: what THPS3's walk tests - an exact zero is not below, -0 is)
bool below(float v) { return std::signbit(v); }

} // namespace

bool load(const void* scene, const uint8_t* data, size_t size)
{
    unload(scene);
    Reader r(std::span<const uint8_t>(data, size));
    uint32_t version = 0;
    uint32_t count = 0;
    if (!r.get(&version) || version != kVersion || !r.get(&count)) {
        return false;
    }
    std::map<uint32_t, Tree> trees;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t checksum = 0;
        Tree tree;
        if (!read_tree(r, &checksum, &tree)) {
            return false;
        }
        trees[checksum] = std::move(tree);
    }
    registry().scenes[scene] = std::move(trees);
    return true;
}

void unload(const void* scene) { registry().scenes.erase(scene); }

uint32_t count(const void* scene)
{
    const auto found = registry().scenes.find(scene);
    return found == registry().scenes.end() ? 0U : static_cast<uint32_t>(found->second.size());
}

// THPS3.exe 0x0051ED40, with the gradients 0x0051D190 hands it, the leaves' triangles as its callback 0x0051E060
// takes them (in each leaf's order). Every operation in floats: THPS3's x87 ran at 24 bits.
bool faces_for_line(uint32_t checksum, uint32_t face_count, const maths::Seg& line, std::vector<uint16_t>& out)
{
    out.clear();
    const Tree* tree = nullptr;
    for (const auto& [scene, trees] : registry().scenes) {
        if (const auto found = trees.find(checksum); found != trees.end() && found->second.face_count == face_count) {
            tree = &found->second;
            break;
        }
    }
    if (tree == nullptr) {
        return false;
    }
    const Point start{line.start.x, line.start.y, line.start.z};
    const Point end{line.end.x, line.end.y, line.end.z};
    // the other two coordinates' change per unit along each axis: 0x0051D190 (1 / the change, 0 when there is none)
    const float dx = end[0] - start[0];
    const float dy = end[1] - start[1];
    const float dz = end[2] - start[2];
    const float per_x = dx != 0.0F ? 1.0F / dx : 0.0F;
    const float per_y = dy != 0.0F ? 1.0F / dy : 0.0F;
    const float per_z = dz != 0.0F ? 1.0F / dz : 0.0F;
    const std::array<float, 6> slope{per_x * dy, per_x * dz, per_y * dx, per_y * dz, per_z * dx, per_z * dy};
    // the point of the line (from `from`) where its coordinate on `axis` is `value`
    const auto at = [&](int axis, float value, const Point& from) -> Point {
        const float along = value - core::at(from, static_cast<size_t>(axis));
        switch (axis) {
        case 0:
            return {value, (along * slope[0]) + from[1], (along * slope[1]) + from[2]};
        case 1:
            return {(along * slope[2]) + from[0], value, (along * slope[3]) + from[2]};
        default:
            return {(along * slope[4]) + from[0], (along * slope[5]) + from[1], value};
        }
    };
    std::array<Pending, kMostPending> pending{};
    size_t depth = 0;
    const auto push = [&](uint8_t kind, uint16_t index, const Point& from, const Point& to) {
        if (depth == pending.size()) {
            return false;
        }
        core::at(pending, depth++) = {.kind = kind, .index = index, .start = from, .end = to};
        return true;
    };
    uint8_t kind = tree->nodes.empty() ? kLeaf : 2;
    uint16_t index = 0;
    Point s = start;
    Point e = end;
    while (true) {
        if (kind == kLeaf) {
            const Leaf& leaf = core::at(std::span<const Leaf>(tree->leaves), index);
            for (uint16_t k = 0; k < leaf.count; ++k) {
                out.push_back(core::at(std::span<const uint16_t>(tree->faces), static_cast<size_t>(leaf.start) + k));
            }
            if (depth == 0) {
                return true;
            }
            const Pending& next = core::at(pending, --depth);
            kind = next.kind;
            index = next.index;
            s = next.start;
            e = next.end;
            continue;
        }
        const Node& n = core::at(std::span<const Node>(tree->nodes), index);
        const int axis = n.axis / kAxisStride;
        const auto a = static_cast<size_t>(axis);
        const float start_left = core::at(s, a) - n.left_value;
        const float end_left = core::at(e, a) - n.left_value;
        const float start_right = core::at(s, a) - n.right_value;
        const float end_right = core::at(e, a) - n.right_value;
        bool pushed = true;
        if (below(start_right) && below(end_right)) {
            // all of it below the right child: the left one
            kind = n.left_kind;
            index = n.left;
        } else if (!below(start_left) && !below(end_left)) {
            // none of it below the left child's top: the right one
            kind = n.right_kind;
            index = n.right;
        } else if (below(start_left) == below(end_left) && below(start_right) == below(end_right)) {
            // all of it in both: both, the whole line - first the child whose value its start is nearer
            if (std::bit_cast<int32_t>(start_right) < std::bit_cast<int32_t>(end_right)) {
                pushed = push(n.right_kind, n.right, s, e);
                kind = n.left_kind;
                index = n.left;
            } else {
                pushed = push(n.left_kind, n.left, s, e);
                kind = n.right_kind;
                index = n.right;
            }
        } else if (below(start_left) != below(end_left) && !below(start_right) && !below(end_right)) {
            // across the left child's top, all of it in the right child: the right one whole, the left one the part
            // below the top
            const Point cut = at(axis, n.left_value, s);
            if (!below(start_left)) {
                pushed = push(n.left_kind, n.left, cut, e);
                kind = n.right_kind;
                index = n.right;
            } else {
                pushed = push(n.right_kind, n.right, s, e);
                kind = n.left_kind;
                index = n.left;
                e = cut;
            }
        } else if (below(start_right) != below(end_right) && below(start_left) && below(end_left)) {
            // across the right child's bottom, all of it in the left child: the left one whole, the right one the part
            // above the bottom
            const Point cut = at(axis, n.right_value, s);
            if (below(start_right)) {
                pushed = push(n.right_kind, n.right, cut, e);
                kind = n.left_kind;
                index = n.left;
            } else {
                pushed = push(n.left_kind, n.left, s, e);
                kind = n.right_kind;
                index = n.right;
                e = cut;
            }
        } else {
            // across both: each child the part on its side
            const Point at_left = at(axis, n.left_value, s);
            const Point at_right = at(axis, n.right_value, s);
            if (below(start_left)) {
                pushed = push(n.right_kind, n.right, at_right, e);
                kind = n.left_kind;
                index = n.left;
                e = at_left;
            } else {
                pushed = push(n.left_kind, n.left, at_left, e);
                kind = n.right_kind;
                index = n.right;
                e = at_right;
            }
        }
        if (!pushed) {
            out.clear(); // (deeper than any of THPS3's trees: the caller's own faces)
            return false;
        }
    }
}

} // namespace render::rw_trees
