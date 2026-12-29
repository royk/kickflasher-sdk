#pragma once
/* Where a firmware image runs from, worked out from the image itself.
 *
 * Internal flash is the default build. BOOT_SRAM and BOOT_QSPI images are
 * stored in QSPI flash and started by the Daisy bootloader, which copies a
 * BOOT_SRAM image to AXI SRAM first. The emulator starts them the way the
 * bootloader leaves them and does not run the bootloader. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint32_t base;         /* vector table */
    uint32_t size;         /* most an image may take there */
    uint32_t effect_index; /* stock firmware's effect_index */
} KfImage;

/* Settled Drive screen of the stock firmware. */
#define KF_DRIVE_HASH 0xa91cf62bu

/* The bootloader leaves its version in backup SRAM. Without it libDaisy
 * assumes an old one that has already set up the clocks and the SDRAM. */
#define KF_BOOT_VERSION_ADDR 0x38800008u
#define KF_BOOT_VERSION 3u /* BootInfo::Version::v6_1 */
/* Firmware writes this before a reset to make the bootloader wait for USB. */
#define KF_BOOT_STATUS_ADDR 0x38800000u
#define KF_BOOT_WAIT 0xB0074EFAu /* BootInfo::Type::INF_TIMEOUT */

static inline uint32_t kf_image_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline int kf_image_bootloaded(const KfImage *image)
{
    return image->base != 0x08000000u;
}

/* Address of effect_index from the ELF symbol table, or 0. */
static inline uint32_t kf_image_effect_symbol(const uint8_t *data, size_t len)
{
    size_t shoff = kf_image_u32(data + 32);
    size_t shentsize = data[46] | (data[47] << 8), shnum = data[48] | (data[49] << 8);
    if (shoff == 0 || shentsize < 40 || shoff > len || shnum * shentsize > len - shoff)
        return 0;
    for (size_t i = 0; i < shnum; i++) {
        const uint8_t *sec = data + shoff + i * shentsize;
        size_t link = kf_image_u32(sec + 24);
        if (kf_image_u32(sec + 4) != 2 || link >= shnum) /* SHT_SYMTAB */
            continue;
        const uint8_t *names = data + shoff + link * shentsize;
        size_t sym_off = kf_image_u32(sec + 16), sym_size = kf_image_u32(sec + 20);
        size_t str_off = kf_image_u32(names + 16), str_size = kf_image_u32(names + 20);
        if (sym_off > len || sym_size > len - sym_off || str_off > len || str_size > len - str_off)
            return 0;
        for (size_t s = 0; s + 16 <= sym_size; s += 16) {
            static const char name[] = "_ZL12effect_index";
            size_t at = kf_image_u32(data + sym_off + s);
            if (at < str_size && sizeof(name) <= str_size - at
                && memcmp(data + str_off + at, name, sizeof(name)) == 0)
                return kf_image_u32(data + sym_off + s + 4);
        }
    }
    return 0;
}

/* Reads an ELF or a raw .bin. Returns -1 if it does not start anywhere known. */
static inline int kf_image_probe(const uint8_t *data, size_t len, KfImage *out)
{
    int elf = len >= 52 && memcmp(data, "\x7f" "ELF", 4) == 0;
    if (len < 8)
        return -1;
    /* A .bin starts with the vector table: stack pointer, reset handler. */
    uint32_t reset = kf_image_u32(data + (elf ? 24 : 4));
    /* effect_index fallbacks for a .bin, which carries no symbols. */
    if (reset >= 0x08000000u && reset < 0x08020000u)
        *out = (KfImage){0x08000000u, 128u * 1024u, 0x24004cd4u};
    else if (reset >= 0x24000000u && reset < 0x24078000u)
        *out = (KfImage){0x24000000u, 480u * 1024u, 0x20004cd4u};
    else if (reset >= 0x90040000u && reset < 0x90800000u)
        *out = (KfImage){0x90040000u, 7936u * 1024u, 0x24004cd4u};
    else
        return -1;
    if (!elf)
        return len <= out->size ? 0 : -1;
    uint32_t symbol = kf_image_effect_symbol(data, len);
    if (symbol)
        out->effect_index = symbol;
    return 0;
}
