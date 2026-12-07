// Loading an image (the engine's own format: a 32-byte header, a palette for 8-bit images, the texels swizzled -
// formats/image_format.h) into a texture: see bitmap_texture.h.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>

#include "base/core/dbg.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/file/file_load.h"
#include "engine/gfx/hd_ui.h"
#include "render_pc/bitmap_texture.h"
#include "formats/image_format.h"
#include "formats/byte_stream.h"
#include "render_pc/pc_d3d_resources.h"
#include "platform/platform_system.h"
#include <gsl/pointers>
#include <array>
#include "platform/crt.h"
#include "engine/gfx/gpu.h"

namespace render {

constexpr int kTextureDepthBits = 0x20;

namespace {

// The image's header: image_format.h (read through its reader).
using image_format::ImageHeader;

// The swizzled texels into rows and 8-bit indices through a palette (the platform layer's).
void unswizzle(void* out, const void* in, uint32_t width, uint32_t height, uint32_t bytes_per_pixel)
{
    const size_t bytes = static_cast<size_t>(width) * height * bytes_per_pixel;
    os_layer::unswizzle(std::span<uint8_t>(static_cast<uint8_t*>(out), bytes),
                        std::span<const uint8_t>(static_cast<const uint8_t*>(in), bytes), {.width = static_cast<int>(width), .height = static_cast<int>(height), .bytes_per_texel_ = bytes_per_pixel});
}
void expand_palette(void* out, const void* indices, uint32_t size, const void* palette)
{
    os_layer::expand_palette(static_cast<uint32_t*>(out), static_cast<const uint8_t*>(indices), static_cast<int>(size),
                             static_cast<const uint32_t*>(palette));
}

gsl::owner<TextureRef*> alloc_pc_texture()
{
    void* memory = memory::alloc(sizeof(TextureRef));
    return memory ? memory::construct_in<TextureRef>(memory) : nullptr;
}

// The texture's sizes from the header: its own (the image's if the size isn't a power of two) and the image's.
void set_sizes(TextureRef* texture, const ImageHeader& header, bool as_image)
{
    if (as_image) {
        texture->width = header.image_width;
        texture->height = header.image_height;
    } else {
        texture->width = static_cast<uint16_t>(header.width);
        texture->height = static_cast<uint16_t>(header.height);
    }
    texture->image_width_ = header.image_width;
    texture->image_height_ = header.image_height;
}

void get_finish(TextureRef* texture)
{
    texture->unknowne_ = 0;
    texture->depth = kTextureDepthBits;
    texture->unknownf_ = 0;
    texture->levels = 1;
    gpu().unlock_texture(texture->texture, 0);
}

// The buffer the stored texels are read into. Not original - HD menu UI (engine/gfx/hd_ui.h): an upscaled image's
// (up to 16 MB) comes from the C runtime's heap, not the game's - the game's heap in use while the front end loads its
// sprites hasn't room for them (the first one made memory::alloc fail and the read end the game).
gsl::owner<void*> new_texel_buffer(uint32_t size, [[maybe_unused]] const ImageHeader& header)
{
    if (hd_ui::image_scale(header.unknown14) != 1) {
        return crt::alloc_block(size);
    }
    return memory::alloc(size);
}
void free_texel_buffer(void* buffer, [[maybe_unused]] const ImageHeader& header)
{
    if (hd_ui::image_scale(header.unknown14) != 1) {
        crt::dealloc(memory::owned_element(buffer)); // (the C runtime's block: the image's)
        return;
    }
    memory::Hub::dealloc(buffer);
}

// Not original - HD menu UI (engine/gfx/hd_ui.h, [features] hd_ui): an upscaled image keeps its full-size
// Direct3D texture but reports the original's sizes, so what sizes itself by them is drawn as large as before.
void apply_hd_scale(TextureRef* texture, const ImageHeader& header)
{
    const uint32_t scale = hd_ui::image_scale(header.unknown14);
    if (scale == 1) {
        return;
    }
    hd_ui::note_image(scale, texture->width, texture->height);
    texture->width = static_cast<uint16_t>(texture->width / scale);
    texture->height = static_cast<uint16_t>(texture->height / scale);
    texture->image_width_ = static_cast<uint16_t>(texture->image_width_ / scale);
    texture->image_height_ = static_cast<uint16_t>(texture->image_height_ / scale);
}

// Not original - HD menu UI (hd_ui.h): an upscaled opaque image (a loading screen) stored as DXT1 blocks, header format
// hd_ui::kFormatDxt1. The texture is made DXT1 (one level: drawn full screen, about 1:1) and the blocks
// are read straight into it; the TextureRef is finished like the 32-bit ones (its sizes divided by apply_hd_scale).
bool is_hd_dxt(const ImageHeader& header)
{
    return header.format == hd_ui::kFormatDxt1 && hd_ui::image_scale(header.unknown14) != 1 && header.width % 4 == 0 &&
           header.height % 4 == 0;
}
uint32_t hd_dxt_size(const ImageHeader& header) { return header.width * header.height / 2; }

// Not original - an image the loaders can't make into its texture is refused (image_format::plan_image: a format they
// don't decode, or texels that wouldn't fit the texture's level - the original read them past the Direct3D surface /
// its palette buffer); a palette within 0x400 bytes.
bool loadable(const ImageHeader& header, bool memory, uint32_t palette_size, image_format::ImagePlan* plan)
{
    if (!image_format::plan_image(header, memory, plan)) {
        return false;
    }
    return !plan->palette || palette_size <= image_format::kPaletteCapacity;
}

} // namespace

// 0x004E0790
gsl::owner<TextureRef*> read_texture_file(const char* name)
{
    file::Hdl file = file::unseal(name, "rb");
    if (!file) {
        return nullptr;
    }
    std::array<uint8_t, image_format::kHeaderSize> header_bytes = {};
    file::get_take_in(header_bytes.data(), image_format::kHeaderSize, 1, file);
    util::ByteReader header_reader(header_bytes.data(), sizeof(header_bytes));
    ImageHeader header;
    image_format::read_image_header(header_reader, &header);
    if (is_hd_dxt(header)) { // (not original - hd_ui.h)
        gsl::owner<TextureRef*> hd = alloc_pc_texture();
        hd->palette = nullptr;
        gpu().create_texture({.width = header.width,
                              .height = header.height,
                              .levels = 1,
                              .usage = 0,
                              .format = gpu_value::kFormatDxt1,
                              .pool = gpu_value::kPoolManaged},
                             &hd->texture);
        set_sizes(hd, header, false);
        GpuLockedRect locked;
        gpu().lock_texture(hd->texture, 0, &locked, nullptr, 0);
        file::get_take_in(locked.bits, static_cast<int>(hd_dxt_size(header)), 1, file);
        file::shut(file);
        get_finish(hd);
        apply_hd_scale(hd, header);
        return hd;
    }
    // Not as they are stored: the image is loaded as it is (no swizzling).
    image_format::ImagePlan plan;
    if (!loadable(header, false, header.palette_size, &plan)) {
        debug::printf("%s: the image doesn't fit its texture\n", name);
        file::shut(file);
        return nullptr;
    }
    const uint32_t bits = plan.bits;
    const bool palettized = plan.palette;
    const bool plain = plan.plain;
    gsl::owner<TextureRef*> texture = alloc_pc_texture();
    texture->palette = nullptr;
    std::array<uint8_t, image_format::kPaletteCapacity> palette{};
    if (palettized) {
        file::get_take_in(palette.data(), static_cast<int>(header.palette_size), 1, file);
    }
    gpu().create_texture({.width = header.width,
                          .height = header.height,
                          .levels = 1,
                          .usage = 0,
                          .format = gpu_value::kFormatA8R8G8B8,
                          .pool = gpu_value::kPoolManaged},
                         &texture->texture);
    if (!texture->texture) { // (not original: a texture the device didn't make - the object stays made and listed)
        file::shut(file);
        return nullptr;
    }
    set_sizes(texture, header, plain);
    const uint32_t size = plan.texel_bytes;
    GpuLockedRect locked;
    gpu().lock_texture(texture->texture, 0, &locked, nullptr, 0);
    if (plain && !palettized) {
        file::get_take_in(locked.bits, static_cast<int>(size), 1, file);
    } else {
        gsl::owner<void*> buffer = new_texel_buffer(size, header);
        file::get_take_in(buffer, static_cast<int>(size), 1, file);
        void* indices = nullptr;
        void* texels = nullptr;
        if (plain) {
            texels = buffer;
        } else {
            texels = palettized ? (indices = memory::alloc(size)) : locked.bits;
            unswizzle(texels, buffer, header.width, header.height, bits >> 3);
        }
        if (palettized) { // (not original: no more texels than the level holds - a plain image's padding was too)
            expand_palette(locked.bits, texels, std::min(size, plan.level_texels), palette.data());
        }
        free_texel_buffer(buffer, header);
        memory::Hub::dealloc(indices);
    }
    file::shut(file);
    get_finish(texture);
    apply_hd_scale(texture, header); // (not original - hd_ui.h)
    return texture;
}

// 0x004E0A90
gsl::owner<TextureRef*> load_texture_memory(const uint8_t* data, size_t data_size)
{
    // Read through image_format's reader, bounded by the image's size (not original: the original read on past it;
    // texels cut short are filled with zeros, an image that doesn't fit its texture is refused).
    util::ByteReader reader(data, data_size);
    ImageHeader header;
    if (!image_format::read_image_header(reader, &header)) {
        return nullptr;
    }
    if (is_hd_dxt(header)) { // (not original - hd_ui.h)
        if (reader.remaining() < hd_dxt_size(header)) {
            return nullptr;
        }
        gsl::owner<TextureRef*> hd = alloc_pc_texture();
        hd->palette = nullptr;
        gpu().create_texture({.width = header.width,
                              .height = header.height,
                              .levels = 1,
                              .usage = 0,
                              .format = gpu_value::kFormatDxt1,
                              .pool = gpu_value::kPoolManaged},
                             &hd->texture);
        if (!hd->texture) {
            return nullptr;
        }
        set_sizes(hd, header, false);
        GpuLockedRect locked;
        gpu().lock_texture(hd->texture, 0, &locked, nullptr, 0);
        reader.bytes(locked.bits, hd_dxt_size(header));
        get_finish(hd);
        apply_hd_scale(hd, header);
        return hd;
    }
    // (the memory loader's palette is always 0x400 bytes)
    image_format::ImagePlan plan;
    if (!loadable(header, true, image_format::kPaletteCapacity, &plan) ||
        (plan.palette && reader.remaining() < image_format::kPaletteCapacity)) {
        return nullptr;
    }
    const uint32_t bits = plan.bits;
    const bool palettized = plan.palette;
    const bool plain = plan.plain;
    gsl::owner<TextureRef*> texture = alloc_pc_texture();
    texture->palette = nullptr;
    std::array<uint8_t, image_format::kPaletteCapacity> palette{};
    if (palettized) {
        reader.bytes(palette.data(), image_format::kPaletteCapacity);
    }
    gpu().create_texture({.width = header.width,
                          .height = header.height,
                          .levels = 1,
                          .usage = 0,
                          .format = gpu_value::kFormatA8R8G8B8,
                          .pool = gpu_value::kPoolManaged},
                         &texture->texture);
    if (!texture->texture) {
        return nullptr; // (the texture object stays made and listed)
    }
    set_sizes(texture, header, plain);
    const uint32_t bytes_per_pixel = bits >> 3;
    const uint32_t size = plan.texel_bytes;
    // The texels: as many as there are, the rest zeros.
    auto copy_texels = [&reader, size](void* into) {
        const size_t available = reader.remaining() < size ? reader.remaining() : size;
        std::memcpy(into, reader.cursor(), available);
        std::memset(std::span<uint8_t>(static_cast<uint8_t*>(into), size).subspan(available).data(), 0, size - available);
    };
    GpuLockedRect locked;
    gpu().lock_texture(texture->texture, 0, &locked, nullptr, 0);
    if (plain && !palettized) {
        copy_texels(locked.bits);
    } else {
        gsl::owner<void*> buffer = new_texel_buffer(size, header);
        copy_texels(buffer);
        void* indices = nullptr;
        void* texels = nullptr;
        if (plain) {
            texels = buffer;
        } else {
            texels = palettized ? (indices = memory::alloc(size)) : locked.bits;
            unswizzle(texels, buffer, header.width, header.height, bytes_per_pixel);
        }
        if (palettized) { // (not original: no more texels than the level holds - a plain image's padding was too)
            expand_palette(locked.bits, texels, std::min(size, plan.level_texels), palette.data());
        }
        free_texel_buffer(buffer, header);
        memory::Hub::dealloc(indices);
    }
    get_finish(texture);
    apply_hd_scale(texture, header); // (not original - hd_ui.h)
    return texture;
}

} // namespace render
