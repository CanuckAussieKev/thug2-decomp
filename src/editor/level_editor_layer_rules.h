#pragma once

#include <cstdint>
#include <string>
#include <vector>

// NOT ORIGINAL - (round EDSETS2) the level editor's layers and parenting, the parts that need no game (ours; see
// level_editor_organize.h): what a member is and how the records write it, a thing in one layer at most, a parent with
// no loops, and the children a parent takes along. Proved by the editor's check program
// (src/editor/check/editor_check.cpp).
namespace frontend::level_editor::organize {

struct Member {
    char kind = 'n'; // 'o' an object, 's' a scene sector, 'n' a node by itself ('c': an older layout's scenery copy)
    uint32_t id = 0;
};
inline bool operator==(const Member& a, const Member& b) { return a.kind == b.kind && a.id == b.id; }

struct Layer {
    std::string name;
    bool shown = true;
    bool locked = false;
    std::vector<Member> members;
};
inline bool operator==(const Layer& a, const Layer& b)
{
    return a.name == b.name && a.shown == b.shown && a.locked == b.locked && a.members == b.members;
}
struct Parent {
    Member child;
    Member parent;
};
inline bool operator==(const Parent& a, const Parent& b) { return a.child == b.child && a.parent == b.parent; }

// A group / label / snapshot / layer name: printable, 1-40 characters after trimming (`out`).
bool clean_name(const std::string& text, std::string* out);

// A member as the records write it ("s:1234ABCD") and read; a list of them ("-": none), any repeat read once.
std::string member_text(const Member& member);
bool member_of_text(const std::string& item, Member* member);
std::string members_text(const std::vector<Member>& members);
bool members_of_text(const std::string& text, std::vector<Member>* members);

// Layers: the one `member` is in (-1: none); `members` put in layer `index`, taken out of any other (an index past the
// end: taken out of every layer); a layer of the name made (false and `why`: the name taken or not clean).
int layer_of(const std::vector<Layer>& layers, const Member& member);
void put_in_layer(std::vector<Layer>* layers, int index, const std::vector<Member>& members);
bool make_layer(std::vector<Layer>* layers, const std::string& wanted, std::string* why);
// A layer's record's text after the keyword ("<name %-escaped by `escape`> <flags> <members>") and one read back
// (false: malformed, the name taken, or a member already in another layer - a thing in one layer at most).
std::string layer_record(const Layer& layer, const std::string& escaped_name);
bool read_layer_record(const std::string& name, const std::string& flags, const std::string& list,
                       const std::vector<Layer>& layers, Layer* out);

// Parenting: `child`'s parent (null: none); set (false and `why`: itself, or one of its own descendants - a loop; a
// parent it had replaced); cleared; the descendants of `roots` (theirs too, each once, none of the roots).
const Member* parent_of(const std::vector<Parent>& parents, const Member& child);
bool set_parent(std::vector<Parent>* parents, const Member& child, const Member& parent, std::string* why);
void clear_parent(std::vector<Parent>* parents, const Member& child);
std::vector<Member> descendants(const std::vector<Parent>& parents, const std::vector<Member>& roots);

} // namespace frontend::level_editor::organize
