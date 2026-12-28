#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "base/core/api.h"
#include "engine/objects/entity.h"
#include "engine/objects/entity_hub.h"
#include <gsl/pointers>
#include <array>
#include <vector>

// GameObjects::EntityHub, the manager of every composite object (the singleton 0x006F0FB8, references
// 0x006F0FBC): the component types (who makes each one), the list of all components of each type, making composite
// objects, and the logic task that updates them all once a frame. Also the COIM heap (the remains of a
// "CCompositeObjectInstanceMgr": a heap of its own, sized by the script command InitCOIM / ResizeCOIMHeap).
// From the disassembly of 0x0045EFD0-0x0045F7A0 (methods __thiscall, RET n = 4 * arguments; the rest __cdecl).
namespace objects {

class ObjectModule;

// A component type's maker: returns a new component (no arguments, cdecl).
using ComponentCreateFunction = ObjectModule* (*)();
// Called once when the type is registered (its member functions for scripts...).
using ComponentRegisterFunction = void (*)();

// (GameEntity's +0x104 bits: COMPOSITE_FLAG_* in entity.h.)

class EntityHub : public MiscHub {
public:
    EntityHub(const EntityHub&) = delete;
    EntityHub& operator=(const EntityHub&) = delete;
    static constexpr int kMaxComponentTypes = 0x80;
    static constexpr int kLogicTaskPriority = -900; // the main loop's logic tasks (the front end's: -2000)

    // 0x0045F6E0: a MiscHub (vtable 0x006476D4), its logic task (priority -900) on the main loop's logic task list,
    // and the member functions of objects (0x00683550) and of composite objects (0x00683268) registered for
    // scripts. The component count isn't set: the instance is made zeroed (0x0045F7A0).
    EntityHub();
    // 0x0045F200 (0x0045F300 the deleting one): the logic task off its list and deleted, then MiscHub's.
    ~EntityHub() override;

    // 0x0045F270: a component type: `create` makes one; `register_function` (if any) is called at once. (No check
    // against kMaxComponentTypes.)
    void enrol_module(uint32_t type, ComponentCreateFunction create, ComponentRegisterFunction register_function);
    // 0x0045F2A0: a new component of `type` (its maker's result), or null for a type not registered.
    ObjectModule* spawn_module(uint32_t type);
    // 0x0045F2D0: the first component of `type` (the newest; each one's +0x14 is the next), or null.
    ObjectModule* find_first_module_of_kind(uint32_t type);
    // 0x0045F3E0: `component` goes to the front of its type's list (its +0x04 type; not registered: nothing).
    void attach_module_of_kind(ObjectModule* component);
    // 0x0045F420: `component` out of its type's list (its +0x14 cleared); not in it: nothing.
    void detach_module_of_kind(ObjectModule* component);

    // 0x0045F330: a new composite object (0x108 bytes, GameEntity's constructor 0x0045E510), of type
    // 0xCDEB9229, registered with this manager. Out of memory: crash (change_species on null).
    gsl::owner<GameEntity*> create_composite_object();
    // 0x0045F3A0: a new composite object set up from `node_data` (0x0045DAD0), with the components `components`
    // names (0x0045DA90, each with `node_data`), then, with `finalize`, its vtable +0x20 (Finalize).
    GameEntity* spawn_entity_from_node(script::Array* components, script::Struct* node_data, bool finalize);

    // 0x0045F4A0: every object's update (GameEntity 0x0045D920), in list order (node priority, highest
    // first), each once even if updates register or unregister objects (the walk starts again from the front,
    // skipping those done - as ObjectHubBase::for_each).
    void tick_frame();
    // 0x0045F5D0: kCompositeFlagPaused set (or cleared) on every object it has now - the same walk.
    void get_freeze(bool pause);

    // NOT ORIGINAL (round TWINTH9) - the objects made since this frame's object walk (tick_frame) ran, updated in this
    // frame by a task of their own run after the one that made them (set_new_objects_update_same_frame): only in a
    // career whose game had that rule. The walk itself updates every object it finds, those made during it too.
    void note_made(GameEntity* object);
    void tick_made_this_frame();

private:
    std::unique_ptr<tasks::Task<EntityHub>> update_job_; // +0x40 running composite_object_manager_task
    uint32_t component_types_{};                         // +0x44

public:
    struct ComponentType {
        uint32_t type;
        ComponentCreateFunction create;
    };
private:
    std::array<ComponentType, kMaxComponentTypes> components_{}; // +0x48
    // NOT ORIGINAL (round TWINTH9) - note_made's state: the walk of this frame has run (set at its end, cleared at its
    // start), the objects made since (not updated yet), and the task that updates them (queued with the first).
    bool walked_ = false;
    std::vector<GameEntity*> made_since_walk_;
    std::unique_ptr<tasks::Task<EntityHub>> made_job_;
};

// NOT ORIGINAL (round TWINTH9) - a career whose game updated an object in the frame it was made, also one made after
// the frame's object walk (career_physics.h EngineDifference kNewObjectsUpdateSameFrame - a level's objects made by its
// load, a Create from a spawned script): its first update then comes in that frame, after the task that made it, not
// in the next frame's walk. Off (every other mode): THUG2's - the next frame.
void set_new_objects_update_same_frame(bool on);
// NOT ORIGINAL (round TWINTH23) - a career whose game cut an object's first update short by the object's class
// (career_physics.h EngineDifference kFirstUpdateByClass - THPS3's): a game object, pedestrian or vehicle made from a
// node is marked when made (GameEntity::mark_first_update) and its first un-suspended update (GameEntity::tick_frame)
// runs only its script (a game object), nothing (a pedestrian) or only its components (a vehicle). Off: THUG2's - the
// whole update from the first; nothing is marked.
void set_first_update_by_class(bool on);
bool first_update_by_class();
// NOT ORIGINAL (round TWINTH27) - a career whose game made its skater's update after the level's node objects
// (career_physics.h EngineDifference kSkaterAfterLevelNodes - THPS3's): ParseNodeArray, once the node objects are made,
// puts each skater back in the object list at the objects' priority, as its newest object there (set_entity_rank - the
// list walks by priority, the newest first in each), so the skater updates before them. Off: THUG2's - the skater's
// priority -500 (Rider's constructor), after every object of priority 0.
inline constexpr int kSourceObjectPriority = 0; // (THPS3.exe's tasks of the skater and the objects: 0x00410520's 0)
inline constexpr int kRiderListPriority = -500; // (THUG2's skater's: the Rider constructor 0x00582D90)
void set_skater_after_level_nodes(bool on);
bool skater_after_level_nodes();
// NOT ORIGINAL (round TWINTH28) - a career whose game ran its skater's update before every object by its task's
// priority (career_physics.h EngineDifference kSkaterBeforeObjects - THPS4's): ParseNodeArray puts each skater in the
// object list at kSourceSkaterFirstPriority, above every object's, so it updates first whenever an object was made.
inline constexpr int kSourceSkaterFirstPriority = 1000; // (THPS4.exe's local skater's logic task: 0x004CD13C's 1000)
void set_skater_before_objects(bool on);
bool skater_before_objects();
// NOT ORIGINAL (round TWINTH27) - the component type made for a structure (CreateComponentFromStructure,
// GameEntity::create_component_from_structure): asked with the type the structure names and the structure; it answers
// the type to make. The game's (game/world/bouncy_object.h): THPS3's bouncy object for a rigid body whose node carries
// THPS3's own parameters (the THPS3 converter's SourceBouncy). Null (the default): the type named.
using ModuleChoice = uint32_t (*)(uint32_t type, script::Struct* params);
void set_module_choice(ModuleChoice choice);

// 0x0045F6D0: the logic task's code: Update on its data (the manager).
void composite_object_manager_task(tasks::Task<EntityHub>* task);

// The singleton (0x006F0FB8).
THUG2_API std::unique_ptr<EntityHub>& object_hub_slot();
// 0x0045F1E0: drop a reference; the last one only forgets the instance (it isn't deleted).
void release_composite_object_manager();
// 0x0045F7A0: the first call with `create` makes it (zeroed, 0x448 bytes); every call takes a reference and returns
// it.
EntityHub* create_composite_object_manager(bool create);

// --- the COIM heap ---
// 0x0045EFD0: "Destroying COIM heap": the instance list (0x006F0DB0, never filled in this build) emptied, each
// entry's object deleted; then the heap removed from the memory manager and its region deleted.
void destroy_coim_heap();
// 0x0045F0B0: the heap destroyed, then, if `size`, made again: "COIMHeap" (bottom-up) over a region of `size` bytes.
// Returns false.
bool create_coim_heap(uint32_t size);
// 0x0045F160 (InitCOIM's work, its parameters 0xBB9A31B5, 0x083FDB95, 0xB0847D54 and the float 0x03D6DE47
// truncated): `a`, `b` and `c` kept (0x006F0D8C, 0x006F0D90 - `b` less a block header becomes the heap's +0x68 -
// and 0x006F0D98), the script integers 0xB5527B89 and 0xD84C26CF read into 0x0067D804 / 0x0067D808, the heap made
// `heapSize` bytes. Nothing else reads any of them.
void init_coim(int a, uint32_t heap_size, int b, int value_c);
// 0x0045F1C0 (ResizeCOIMHeap's work): the heap made again `size` bytes, or destroyed for 0.
void resize_coim_heap(uint32_t size);

} // namespace objects

namespace objects {
// The script member table's records (their code is filled in by game/commands/member_function_code.cpp).
constexpr std::size_t kCompositeObjectMemberFunctionCount = 31;
std::array<script::MemberFunctionEntry, kCompositeObjectMemberFunctionCount>& composite_object_member_functions();
constexpr std::size_t kObjectMemberFunctionCount = 17;
std::array<script::MemberFunctionEntry, kObjectMemberFunctionCount>& object_member_functions();
} // namespace objects
