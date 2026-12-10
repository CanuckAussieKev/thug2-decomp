// NOT ORIGINAL - thug2_text_blur_check.exe (round PANELCRASH): a text element's blur effect turned on and off - its text
// object lists (LabelWidget::make_text_objects, engine/ui/text_element.h) must hold a pointer per text object. Each list
// is a block of the front end heap; the original's count * 4 is its 32-bit pointers, and on x64 a blurred text's 17
// pointers overran the block by 68 bytes into whatever the heap had put after it - a won goal's "Complete!" line
// (THUG2's and THPS4's panel_message_goalcompleteline2: SetProps blur_effect) overwrote a sprite's vtable.
//
// Each case lays a block out in the front end heap as the game does - a hole the size of the original's list with a
// neighbour after it - turns the blur on, and checks that the neighbour's bytes are untouched, and that every text
// object goes back to the text pool when the blur is turned off.
//   thug2_text_blur_check            (exit 0: every check passed)

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>

#include "tests/no_error_dialogs.h"
#include "engine/gfx/engine_text.h"
#include "engine/gfx/screen_2d.h"
#include "engine/memory/arena_alloc.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/memory/memory_sizes.h"
#include "engine/memory/slab_bank.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/ui/text_element.h"
#include "render_pc/pc_font.h"
#include <gsl/pointers>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAILED: %s\n", what);
    }
}

constexpr uint32_t kTextPool = 128;
constexpr int kBlurTexts = 17;           // text_element.cpp kTextObjectCount
constexpr unsigned int kNeighbourBytes = 256;
constexpr uint8_t kNeighbourFill = 0xA5;

void set_up()
{
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    script::create_symbol_table();
    memory::slot_pool_setup::set_up({.index = 0, .count = memory::sizes::at_hand().hash_items_});
    script::create_script_pools();
    render::allocate_text_pool(kTextPool);
}

uint32_t free_texts()
{
    uint32_t count = 0;
    for (const render::GlyphString* text = render::screen_2d().free_texts(); text; text = text->next_free()) {
        ++count;
    }
    return count;
}

// A block of the front end heap.
void* front_end_alloc(unsigned int size)
{
    memory::Hub* hub = memory::Hub::get_pull();
    hub->enter_heap_scope(hub->front_end_heap());
    void* block = memory::alloc(size);
    memory::Hub::get_pull()->leave_heap_scope();
    return block;
}

// A neighbour block: its header (the heap's: allocator, size, marker) as it was made, and its bytes.
struct Neighbour {
    void* block{};
    std::array<uint8_t, memory::kBlockHeaderSize> header{};
};

Neighbour make_neighbour()
{
    Neighbour made;
    made.block = front_end_alloc(kNeighbourBytes);
    std::memset(made.block, kNeighbourFill, kNeighbourBytes);
    std::memcpy(made.header.data(), memory::ChunkPrefix::get_of(made.block), made.header.size());
    return made;
}

// Its header and its bytes as they were made.
bool untouched(const Neighbour& neighbour)
{
    if (std::memcmp(neighbour.header.data(), memory::ChunkPrefix::get_of(neighbour.block), neighbour.header.size()) != 0) {
        return false;
    }
    const std::span<const uint8_t> bytes(static_cast<const uint8_t*>(neighbour.block), kNeighbourBytes);
    for (const uint8_t byte : bytes) {
        if (byte != kNeighbourFill) {
            return false;
        }
    }
    return true;
}

// The blur turned on with the front end heap laid out as the game had it: a free hole the size of the original's text
// list (17 * 4 bytes - where an x64 list of that size went), the block after it in use.
void check_blur(bool shadow, const char* name)
{
    gsl::owner<frontend::LabelWidget*> label{memory::make_owned<frontend::LabelWidget>()};
    if (shadow) {
        label->set_shadow(true);
        label->make_text_objects(label->num(), true);
    }
    const uint32_t pool_before = free_texts() + static_cast<uint32_t>(shadow ? 2 : 1); // (its own text objects too)
    // the hole and its neighbour (one hole per list the blur makes: the shadows' first, then the texts')
    std::array<void*, 2> holes{};
    std::array<Neighbour, 2> neighbours{};
    const int lists = shadow ? 2 : 1;
    for (int i = 0; i < lists; ++i) {
        holes.at(static_cast<size_t>(i)) = front_end_alloc(kBlurTexts * 4);
        neighbours.at(static_cast<size_t>(i)) = make_neighbour();
    }
    for (int i = 0; i < lists; ++i) {
        memory::dealloc(holes.at(static_cast<size_t>(i)));
    }

    label->enable_blur();
    std::printf("%s: %d text objects, the pool %u -> %u\n", name, label->num(), pool_before, free_texts());
    check(label->num() == kBlurTexts, "the blur's 17 text objects");
    check(free_texts() == pool_before - static_cast<uint32_t>(kBlurTexts * lists), "each text object taken from the pool");
    for (int i = 0; i < lists; ++i) {
        check(untouched(neighbours.at(static_cast<size_t>(i))), "the block after the text list untouched");
    }

    label->disable_blur();
    check(label->num() == 1, "one text object without the blur");
    check(free_texts() == pool_before - static_cast<uint32_t>(lists), "the blur's text objects back in the pool");
    // (the element is left: destroying an entity needs the script host, which this check doesn't install)
    for (int i = 0; i < lists; ++i) {
        const Neighbour& neighbour = neighbours.at(static_cast<size_t>(i));
        const bool intact = untouched(neighbour);
        check(intact, "the neighbour still untouched");
        if (intact) { // (a block whose header was overwritten can't be given back)
            memory::dealloc(neighbour.block);
        }
    }
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    set_up();
    check_blur(false, "blur");
    check_blur(true, "blur with a shadow");
    std::printf("text blur check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
