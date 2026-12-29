/* Native Cortex-M7 machine for Kickflasher firmware.
 *
 * Port of emu/kf_emu.py: same memory map, boot peripherals, software
 * SysTick/NVIC, SAI DMA audio, and ST7789 framebuffer in SDRAM.
 */

#include "kf_emu.h"
#include "kf_controls.h"
#include "kf_image.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <unicorn/unicorn.h>

#define FLASH_BASE 0x08000000u
#define FLASH_SIZE (128u * 1024u)
#define ITCM_BASE 0x00000000u
#define ITCM_SIZE (64u * 1024u)
#define DTCM_BASE 0x20000000u
#define DTCM_SIZE (128u * 1024u)
#define AXI_BASE 0x24000000u
#define AXI_SIZE (512u * 1024u)
#define D2_BASE 0x30000000u
#define D2_SIZE (288u * 1024u)
#define D3_BASE 0x38000000u
#define D3_SIZE (64u * 1024u)
#define BKPSRAM_BASE 0x38800000u
#define BKPSRAM_SIZE (4u * 1024u)
#define SDRAM_BASE 0xC0000000u
#define SDRAM_SIZE (64u * 1024u * 1024u)
#define QSPI_MEM_BASE 0x90000000u
#define QSPI_MEM_SIZE (8u * 1024u * 1024u)
#define PPB_BASE 0xE0000000u
#define PPB_SIZE 0x00100000u

#define SYST_CSR 0xE000E010u
#define SYST_CVR 0xE000E018u
#define NVIC_ISER 0xE000E100u
#define NVIC_ICER 0xE000E180u
#define SCB_VTOR 0xE000ED08u
#define SCB_CPACR 0xE000ED88u

#define RCC_BASE 0x58024400u
#define PWR_BASE 0x58024800u
#define FLASH_R_BASE 0x52002000u
#define FMC_BANK5_6 0x52004140u
#define QSPI_BASE 0x52005000u
#define GPIO_BASE 0x58020000u
#define SPI1_BASE 0x40013000u
#define SPI3_BASE 0x40003C00u
#define TIM2_BASE 0x40000000u
#define TIM3_BASE 0x40000400u
#define TIM5_BASE 0x40000C00u
#define UART4_BASE 0x40004C00u
#define MIDI_QUEUE 256
#define DMA1_BASE 0x40020000u
#define ADC1_BASE 0x40022000u
#define SAI1_BASE 0x40015800u
#define USB_HS_BASE 0x40040000u
#define USB_FS_BASE 0x40080000u
#define RNG_BASE 0x48021800u
#define SYSCFG_BASE 0x58000400u

#define GPIO_IDR 0x10u
#define GPIO_ODR 0x14u
#define GPIO_BSRR 0x18u

#define SPI_SR 0x14u
#define SPI_IFCR 0x18u
#define SPI_TXDR 0x20u
#define SPI_SR_TXP (1u << 1)
#define SPI_SR_EOT (1u << 3)
#define SPI_SR_TXTF (1u << 4)

#define EXC_RETURN_THREAD_MSP 0xFFFFFFE9u
#define IRQ_SYSTICK 15
#define IRQ_DMA1_STREAM1 (16 + 12)

#define FB_ADDR 0xC0000000u

#define SLICE_INSNS 80000
#define RUN_SLICE_INSNS 12000
#define HANDLER_INSNS 480000
#define HANDLER_STEP 4000
#define MAX_RAM_BLOCKS 64

typedef struct {
    uint32_t base;
    uint32_t size;
    uint8_t *buf;
} RamBlock;

struct KfMachine {
    uc_engine *mu;
    uc_engine *helper;
    RamBlock ram[MAX_RAM_BLOCKS];
    int ram_count;
    KfImage image;
    uint32_t nvic_iser[8];
    uint32_t tim2_cnt;
    int audio_phase;
    int audio_callbacks;
    int spi1_bytes;
    int spi3_bytes;
    KfEncoder knobs[KF_KNOBS];
    KfSwitches switches;
    int feet[2];
    float host_in3[KF_AUDIO_FRAMES];
    uint8_t midi[MIDI_QUEUE]; /* bytes waiting in UART4 */
    unsigned midi_first, midi_count;
    int in_exception;
    int pending_exc_return;
    int pending_audio;
    uint32_t pending_audio_offset;
    int pending_audio_words;
    int booted;
    int use_host_audio;
    float host_in[KF_AUDIO_FRAMES * 2];
    float host_out[KF_AUDIO_FRAMES * 2];
    uint32_t spi_fast_pc;
    uc_hook spi_fast_hook;
    int spi_fast_hooked;
    char stop_reason[160];
};

static const int CORE_REGS[] = {
    UC_ARM_REG_R0,  UC_ARM_REG_R1,  UC_ARM_REG_R2,  UC_ARM_REG_R3,
    UC_ARM_REG_R4,  UC_ARM_REG_R5,  UC_ARM_REG_R6,  UC_ARM_REG_R7,
    UC_ARM_REG_R8,  UC_ARM_REG_R9,  UC_ARM_REG_R10, UC_ARM_REG_R11,
    UC_ARM_REG_R12, UC_ARM_REG_SP,  UC_ARM_REG_LR,  UC_ARM_REG_PC,
    UC_ARM_REG_XPSR, UC_ARM_REG_FPSCR,
};

static const int PIN_FEET[2][2] = {{3, 2}, {1, 6}};
static const int PIN_TFT_CS[2] = {6, 10};
static const int PIN_TFT_DC[2] = {1, 7};
static const int PIN_SEED3[2] = {7, 6};

static uint32_t align_up(uint32_t value, uint32_t align)
{
    return (value + align - 1u) & ~(align - 1u);
}

static uint32_t read_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t read_u16_le(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t reg_read(uc_engine *uc, int reg)
{
    uint32_t value = 0;
    uc_reg_read(uc, reg, &value);
    return value;
}

static void reg_write(uc_engine *uc, int reg, uint32_t value)
{
    uc_reg_write(uc, reg, &value);
}

static uint32_t mem_read32(KfMachine *m, uint32_t addr)
{
    uint32_t value = 0;
    uc_mem_read(m->mu, addr, &value, 4);
    return value;
}

static void mem_write32(KfMachine *m, uint32_t addr, uint32_t value)
{
    uc_mem_write(m->mu, addr, &value, 4);
}

static void set_stop(KfMachine *m, const char *msg)
{
    snprintf(m->stop_reason, sizeof(m->stop_reason), "%s", msg);
}

static int map_ram(KfMachine *m, uint32_t base, uint32_t size)
{
    size = align_up(size, 0x1000);
    for (int i = 0; i < m->ram_count; i++) {
        if (m->ram[i].base == base && m->ram[i].size == size)
            return 0;
    }
    if (m->ram_count >= MAX_RAM_BLOCKS)
        return -1;
    uint8_t *buf = (uint8_t *)aligned_alloc(0x1000, size);
    if (!buf)
        return -1;
    memset(buf, 0, size);
    if (uc_mem_map_ptr(m->mu, base, size, UC_PROT_ALL, buf) != UC_ERR_OK) {
        free(buf);
        return -1;
    }
    if (m->helper)
        uc_mem_map_ptr(m->helper, base, size, UC_PROT_ALL, buf);
    m->ram[m->ram_count++] = (RamBlock){base, size, buf};
    return 0;
}

static int map_memory(KfMachine *m)
{
    const uint32_t regions[][2] = {
        {ITCM_BASE, ITCM_SIZE},
        {FLASH_BASE, FLASH_SIZE},
        {DTCM_BASE, DTCM_SIZE},
        {AXI_BASE, AXI_SIZE},
        {D2_BASE, D2_SIZE},
        {D3_BASE, D3_SIZE},
        {BKPSRAM_BASE, BKPSRAM_SIZE},
        {SDRAM_BASE, SDRAM_SIZE},
        {QSPI_MEM_BASE, QSPI_MEM_SIZE},
        {0x40000000u, 0x00100000u},
        {0x48020000u, 0x00010000u},
        {0x50000000u, 0x00100000u},
        {0x52000000u, 0x00010000u},
        {0x58000000u, 0x00010000u},
        {0x58020000u, 0x00010000u},
        {0x5C000000u, 0x00010000u},
        {PPB_BASE, PPB_SIZE},
    };
    for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); i++) {
        if (map_ram(m, regions[i][0], regions[i][1]) != 0)
            return -1;
    }
    return 0;
}

static int load_elf(KfMachine *m, const uint8_t *data, size_t len)
{
    if (len < 52 || memcmp(data, "\x7f" "ELF", 4) != 0 || data[4] != 1)
        return -1;
    uint32_t phoff = read_u32_le(data + 28);
    uint16_t phentsize = read_u16_le(data + 42);
    uint16_t phnum = read_u16_le(data + 44);
    for (uint16_t i = 0; i < phnum; i++) {
        const uint8_t *ph = data + phoff + (uint32_t)i * phentsize;
        if (ph + 32 > data + len)
            return -1;
        uint32_t p_type = read_u32_le(ph);
        uint32_t p_offset = read_u32_le(ph + 4);
        uint32_t p_vaddr = read_u32_le(ph + 8);
        uint32_t p_paddr = read_u32_le(ph + 12);
        uint32_t p_filesz = read_u32_le(ph + 16);
        uint32_t p_memsz = read_u32_le(ph + 20);
        if (p_type != 1 || p_memsz == 0)
            continue;
        if (p_filesz) {
            if (p_offset + p_filesz > len)
                return -1;
            uc_mem_write(m->mu, p_vaddr, data + p_offset, p_filesz);
            if (p_paddr != p_vaddr)
                uc_mem_write(m->mu, p_paddr, data + p_offset, p_filesz);
        }
        if (p_memsz > p_filesz) {
            uint32_t zeros = p_memsz - p_filesz;
            uint8_t *z = calloc(1, zeros);
            if (!z)
                return -1;
            uc_mem_write(m->mu, p_vaddr + p_filesz, z, zeros);
            free(z);
        }
    }
    return 0;
}

static int load_bin(KfMachine *m, const uint8_t *data, size_t len)
{
    return uc_mem_write(m->mu, m->image.base, data, len) == UC_ERR_OK ? 0 : -1;
}

static uint32_t usb_base(uint32_t addr)
{
    if (addr >= USB_HS_BASE && addr < USB_HS_BASE + 0x2000)
        return USB_HS_BASE;
    if (addr >= USB_FS_BASE && addr < USB_FS_BASE + 0x2000)
        return USB_FS_BASE;
    return 0;
}

static uint32_t read_rcc(KfMachine *m, uint32_t addr)
{
    uint32_t val = mem_read32(m, addr);
    uint32_t off = addr - RCC_BASE;
    if (off == 0x00) {
        val = (val & (1u << 0)) ? (val | (1u << 2)) : (val & ~(1u << 2));
        val = (val & (1u << 7)) ? (val | (1u << 8)) : (val & ~(1u << 8));
        val = (val & (1u << 12)) ? (val | (1u << 13)) : (val & ~(1u << 13));
        val = (val & (1u << 16)) ? (val | (1u << 17)) : (val & ~(1u << 17));
        val = (val & (1u << 24)) ? (val | (1u << 25)) : (val & ~(1u << 25));
        val = (val & (1u << 26)) ? (val | (1u << 27)) : (val & ~(1u << 27));
        val = (val & (1u << 28)) ? (val | (1u << 29)) : (val & ~(1u << 29));
    } else if (off == 0x10) {
        uint32_t sw = val & 0x7u;
        val = (val & ~0x38u) | (sw << 3);
    }
    return val;
}

static int pin_level(KfMachine *m, int port, int pin)
{
    if (port == PIN_SEED3[0] && pin == PIN_SEED3[1])
        return 0;
    if (port == KF_SWITCHES_CLOCK_PORT && pin == KF_SWITCHES_DATA)
        return m->switches.shift >> 7;
    for (int i = 0; i < 2; i++) {
        if (PIN_FEET[i][0] == port && PIN_FEET[i][1] == pin)
            return m->feet[i] ? 0 : 1;
    }
    int knob = kf_encoder_level(m->knobs, port, pin);
    if (knob >= 0)
        return knob;
    uint32_t moder = mem_read32(m, GPIO_BASE + (uint32_t)port * 0x400u);
    uint32_t mode = (moder >> (pin * 2)) & 0x3u;
    if (mode == 0)
        return 1;
    uint32_t odr = mem_read32(m, GPIO_BASE + (uint32_t)port * 0x400u + GPIO_ODR);
    return (int)((odr >> pin) & 1u);
}

static uint32_t read_gpio(KfMachine *m, uint32_t addr)
{
    int port = (int)((addr - GPIO_BASE) / 0x400u);
    uint32_t off = (addr - GPIO_BASE) % 0x400u;
    if (off != GPIO_IDR)
        return mem_read32(m, addr & ~3u);
    uint32_t idr = 0;
    for (int pin = 0; pin < 16; pin++) {
        if (pin_level(m, port, pin))
            idr |= 1u << pin;
    }
    return idr;
}

static int mmio_read(KfMachine *m, uint32_t addr, uint32_t *out)
{
    if (addr >= RCC_BASE && addr < RCC_BASE + 0x120) {
        *out = read_rcc(m, addr);
        return 1;
    }
    if (addr >= PWR_BASE && addr < PWR_BASE + 0x30) {
        uint32_t val = mem_read32(m, addr);
        uint32_t off = addr - PWR_BASE;
        if (off == 0x04 || off == 0x18)
            val |= 1u << 13;
        *out = val;
        return 1;
    }
    if (addr >= FLASH_R_BASE && addr < FLASH_R_BASE + 0x170) {
        uint32_t val = mem_read32(m, addr);
        uint32_t off = addr - FLASH_R_BASE;
        if (off == 0x10 || off == 0x110)
            val &= ~0x7u;
        *out = val;
        return 1;
    }
    if (addr >= GPIO_BASE && addr < GPIO_BASE + 0x2C00) {
        *out = read_gpio(m, addr);
        return 1;
    }
    if (addr == SPI1_BASE + SPI_SR || addr == SPI3_BASE + SPI_SR) {
        *out = SPI_SR_TXP | SPI_SR_EOT | SPI_SR_TXTF;
        return 1;
    }
    /* SAI block SR. HAL waits until TX FIFO is not empty after DMA start. */
    if (addr == SAI1_BASE + 0x18u || addr == SAI1_BASE + 0x38u) {
        *out = (mem_read32(m, addr) & ~0x00070000u) | 0x00030000u;
        return 1;
    }
    if (addr == UART4_BASE + 0x1C) { /* ISR: ready to send, and maybe a byte */
        *out = (1u << 22) | (1u << 21) | (1u << 7) | (1u << 6) | (m->midi_count ? 1u << 5 : 0u);
        return 1;
    }
    if (addr == UART4_BASE + 0x24) { /* RDR */
        *out = m->midi_count ? m->midi[m->midi_first] : 0;
        if (m->midi_count) {
            m->midi_first = (m->midi_first + 1) % MIDI_QUEUE;
            m->midi_count--;
        }
        return 1;
    }
    if (addr >= TIM2_BASE && addr < TIM2_BASE + 0x70) {
        if (addr == TIM2_BASE + 0x24) {
            m->tim2_cnt = (m->tim2_cnt + 1000u) & 0xFFFFFFFFu;
            *out = m->tim2_cnt;
        } else {
            *out = mem_read32(m, addr);
        }
        return 1;
    }
    if (addr >= QSPI_BASE && addr < QSPI_BASE + 0x34) {
        uint32_t off = addr - QSPI_BASE;
        if (off == 0x08)
            *out = (mem_read32(m, addr) | 0x0Eu) & ~0x20u;
        else if (off == 0x20)
            *out = 0x02;
        else
            *out = mem_read32(m, addr);
        return 1;
    }
    if (addr >= FMC_BANK5_6 && addr < FMC_BANK5_6 + 0x20) {
        *out = mem_read32(m, addr) & ~0x20u;
        return 1;
    }
    if (addr >= ADC1_BASE && addr < ADC1_BASE + 0xD0) {
        uint32_t off = addr - ADC1_BASE;
        uint32_t val = mem_read32(m, addr);
        if (off == 0x00) {
            val |= 1u << 0;
            val &= ~(1u << 8);
        } else if (off == 0x08) {
            val &= ~((1u << 31) | (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3));
            val |= 1u << 0;
        }
        *out = val;
        return 1;
    }
    uint32_t ubase = usb_base(addr);
    if (ubase) {
        uint32_t off = addr - ubase;
        uint32_t val = mem_read32(m, addr);
        if (off == 0x10) {
            val |= 1u << 31;
            val &= ~((1u << 0) | (1u << 4) | (1u << 5));
        } else if (off == 0x14) {
            val &= ~1u;
        }
        *out = val;
        return 1;
    }
    if (addr >= RNG_BASE && addr < RNG_BASE + 0x10) {
        uint32_t off = addr - RNG_BASE;
        if (off == 0x04)
            *out = mem_read32(m, addr) | 1u;
        else if (off == 0x08)
            *out = 0xA5A5A5A5u;
        else
            *out = mem_read32(m, addr);
        return 1;
    }
    if (addr >= SYSCFG_BASE && addr < SYSCFG_BASE + 0x400) {
        if (addr == SYSCFG_BASE + 0x20) {
            *out = mem_read32(m, addr) | (1u << 8);
            return 1;
        }
    }
    if (addr == SYST_CVR) {
        *out = 0;
        return 1;
    }
    if (addr >= NVIC_ISER && addr < NVIC_ISER + 0x20) {
        *out = m->nvic_iser[(addr - NVIC_ISER) / 4];
        return 1;
    }
    return 0;
}

static int cs_low(KfMachine *m)
{
    uint32_t odr = mem_read32(m, GPIO_BASE + (uint32_t)PIN_TFT_CS[0] * 0x400u + GPIO_ODR);
    return ((odr >> PIN_TFT_CS[1]) & 1u) == 0;
}

static int dc_high(KfMachine *m)
{
    uint32_t odr = mem_read32(m, GPIO_BASE + (uint32_t)PIN_TFT_DC[0] * 0x400u + GPIO_ODR);
    return ((odr >> PIN_TFT_DC[1]) & 1u) == 1;
}

static void spi_tx(KfMachine *m, uint32_t base, uint8_t byte);

static uint32_t find_spi_fast(KfMachine *m)
{
    static const uint8_t sig[] = {
        0x2d, 0xe9, 0xf8, 0x43, 0x1d, 0x46, 0x90, 0xf8,
        0x80, 0x30, 0x01, 0x2b, 0x00, 0xf0, 0xc0, 0x80
    };
    uint32_t found = 0;
    uint8_t *code = malloc(m->image.size);
    if (code && uc_mem_read(m->mu, m->image.base, code, m->image.size) == UC_ERR_OK) {
        for (uint32_t i = 0; i + sizeof(sig) <= m->image.size && !found; i++) {
            if (memcmp(code + i, sig, sizeof(sig)) == 0)
                found = m->image.base + i;
        }
    }
    free(code);
    return found;
}

static int spi_fast(KfMachine *m)
{
    uint32_t pc = reg_read(m->mu, UC_ARM_REG_PC) & ~1u;
    uint32_t hspi, buf, size, inst, base;
    uint8_t byte;
    if (!m->spi_fast_pc || pc != m->spi_fast_pc)
        return 0;
    hspi = reg_read(m->mu, UC_ARM_REG_R0);
    buf = reg_read(m->mu, UC_ARM_REG_R1);
    size = reg_read(m->mu, UC_ARM_REG_R2) & 0xffffu;
    if (!hspi || !buf || !size)
        return 0;
    inst = mem_read32(m, hspi);
    if (inst == SPI1_BASE)
        base = SPI1_BASE;
    else if (inst == SPI3_BASE)
        base = SPI3_BASE;
    else
        return 0;
    for (uint32_t i = 0; i < size; i++) {
        if (uc_mem_read(m->mu, buf + i, &byte, 1) != UC_ERR_OK)
            return 0;
        spi_tx(m, base, byte);
    }
    reg_write(m->mu, UC_ARM_REG_R0, 0);
    reg_write(m->mu, UC_ARM_REG_PC, reg_read(m->mu, UC_ARM_REG_LR) | 1u);
    return 1;
}

static void hook_spi_fast(uc_engine *uc, uint64_t address, uint32_t size, void *user)
{
    KfMachine *m = user;
    (void)uc;
    (void)size;
    if ((address & ~1u) != m->spi_fast_pc)
        return;
    if (spi_fast(m))
        uc_emu_stop(m->mu);
}

static void spi_tx(KfMachine *m, uint32_t base, uint8_t byte)
{
    if (base == SPI1_BASE) {
        m->spi1_bytes++;
        (void)cs_low;
        (void)dc_high;
    } else {
        m->spi3_bytes++;
    }
}

static void write_gpio(KfMachine *m, uint32_t addr, uint32_t value)
{
    int port = (int)((addr - GPIO_BASE) / 0x400u);
    uint32_t off = (addr - GPIO_BASE) % 0x400u;
    if (off != GPIO_BSRR)
        return;
    uint32_t odr_addr = GPIO_BASE + (uint32_t)port * 0x400u + GPIO_ODR;
    uint32_t odr = mem_read32(m, odr_addr);
    odr |= value & 0xFFFFu;
    odr &= ~((value >> 16) & 0xFFFFu);
    mem_write32(m, odr_addr, odr);
    if (port == KF_SWITCHES_PORT || port == KF_SWITCHES_CLOCK_PORT)
        kf_switches_step(&m->switches,
                         (int)(mem_read32(m, GPIO_BASE + KF_SWITCHES_PORT * 0x400u + GPIO_ODR) >> KF_SWITCHES_LOAD & 1u),
                         (int)(mem_read32(m, GPIO_BASE + KF_SWITCHES_CLOCK_PORT * 0x400u + GPIO_ODR) >> KF_SWITCHES_CLOCK & 1u));
}

static void mmio_write(KfMachine *m, uint32_t addr, uint32_t value)
{
    if ((addr >= SPI1_BASE + SPI_TXDR && addr < SPI1_BASE + SPI_TXDR + 4) ||
        (addr >= SPI3_BASE + SPI_TXDR && addr < SPI3_BASE + SPI_TXDR + 4)) {
        uint32_t base = (addr >= SPI1_BASE && addr < SPI1_BASE + 0x400) ? SPI1_BASE : SPI3_BASE;
        spi_tx(m, base, (uint8_t)(value & 0xFF));
    }
    if (addr >= GPIO_BASE && addr < GPIO_BASE + 0x2C00)
        write_gpio(m, addr, value);
    uint32_t ubase = usb_base(addr);
    if (ubase && (addr - ubase) == 0x10) {
        uint32_t stored = mem_read32(m, ubase + 0x10);
        stored &= ~((1u << 0) | (1u << 4) | (1u << 5));
        stored |= 1u << 31;
        mem_write32(m, ubase + 0x10, stored);
    }
    if (addr >= NVIC_ISER && addr < NVIC_ISER + 0x20) {
        uint32_t idx = (addr - NVIC_ISER) / 4;
        m->nvic_iser[idx] |= value;
        mem_write32(m, NVIC_ISER + idx * 4, m->nvic_iser[idx]);
    } else if (addr >= NVIC_ICER && addr < NVIC_ICER + 0x20) {
        uint32_t idx = (addr - NVIC_ICER) / 4;
        m->nvic_iser[idx] &= ~value;
        mem_write32(m, NVIC_ISER + idx * 4, m->nvic_iser[idx]);
    }
    if (addr == DMA1_BASE + 8 || addr == DMA1_BASE + 12) {
        uint32_t status = (addr < DMA1_BASE + 12) ? DMA1_BASE : DMA1_BASE + 4;
        mem_write32(m, status, mem_read32(m, status) & ~value);
    }
    if (addr == SPI1_BASE + SPI_IFCR || addr == SPI3_BASE + SPI_IFCR) {
        uint32_t sr = (addr - SPI_IFCR) + SPI_SR;
        mem_write32(m, sr, mem_read32(m, sr) & ~value);
    }
}

static void hook_read(uc_engine *uc, uc_mem_type type, uint64_t address, int size,
                      int64_t value, void *user)
{
    (void)uc;
    (void)type;
    (void)size;
    (void)value;
    KfMachine *m = user;
    uint32_t modeled = 0;
    uint32_t aligned = (uint32_t)address & ~3u;
    if (mmio_read(m, aligned, &modeled))
        mem_write32(m, aligned, modeled);
}

static void hook_write(uc_engine *uc, uc_mem_type type, uint64_t address, int size,
                       int64_t value, void *user)
{
    (void)uc;
    (void)type;
    (void)size;
    mmio_write(user, (uint32_t)address, (uint32_t)value);
}

static bool hook_unmapped(uc_engine *uc, uc_mem_type type, uint64_t address, int size,
                          int64_t value, void *user)
{
    (void)size;
    (void)value;
    KfMachine *m = user;
    uint32_t addr = (uint32_t)address;
    uint32_t page = addr & ~0xFFFu;
    if ((addr >= 0x40000000u && addr < 0x60000000u) ||
        (addr >= 0xE0000000u && addr < 0xE0100000u)) {
        return map_ram(m, page, 0x1000) == 0;
    }
    if (type == UC_MEM_FETCH_UNMAPPED && (addr & 0xFFFFFF00u) == 0xFFFFFF00u) {
        m->pending_exc_return = 1;
        uc_emu_stop(uc);
        return false;
    }
    char buf[160];
    snprintf(buf, sizeof(buf), "unmapped 0x%08x pc=0x%08x", addr, kf_pc(m));
    set_stop(m, buf);
    uc_emu_stop(uc);
    return false;
}

static int irq_enabled(KfMachine *m, int irq)
{
    if (irq < 16)
        return 1;
    int ext = irq - 16;
    return (m->nvic_iser[ext / 32] & (1u << (ext % 32))) != 0;
}

static int enter_exception(KfMachine *m, int irq)
{
    if (m->in_exception)
        return 0;
    if (reg_read(m->mu, UC_ARM_REG_PRIMASK) & 1u)
        return 0;
    if (irq >= 16 && !irq_enabled(m, irq))
        return 0;
    uint32_t vtor = mem_read32(m, SCB_VTOR);
    if (!vtor)
        vtor = m->image.base;
    uint32_t handler = mem_read32(m, vtor + (uint32_t)irq * 4u);
    if (!handler)
        return 0;
    uint32_t sp = reg_read(m->mu, UC_ARM_REG_SP);
    uint32_t xpsr = reg_read(m->mu, UC_ARM_REG_XPSR);
    uint32_t pc = reg_read(m->mu, UC_ARM_REG_PC);
    uint32_t frame[8] = {
        reg_read(m->mu, UC_ARM_REG_R0),
        reg_read(m->mu, UC_ARM_REG_R1),
        reg_read(m->mu, UC_ARM_REG_R2),
        reg_read(m->mu, UC_ARM_REG_R3),
        reg_read(m->mu, UC_ARM_REG_R12),
        reg_read(m->mu, UC_ARM_REG_LR),
        pc & ~1u,
        xpsr,
    };
    uint32_t sregs[16];
    uint32_t fpscr = reg_read(m->mu, UC_ARM_REG_FPSCR);
    for (int i = 0; i < 16; i++)
        sregs[i] = reg_read(m->mu, UC_ARM_REG_S0 + i);
    if (sp & 4u) {
        sp -= 4;
        frame[7] |= 1u << 9;
    }
    /* Cortex-M7 stacks S0-S15 and FPSCR above the integer frame. */
    sp -= 0x48u;
    for (int i = 0; i < 16; i++)
        mem_write32(m, sp + (uint32_t)i * 4u, sregs[i]);
    mem_write32(m, sp + 0x40u, fpscr);
    mem_write32(m, sp + 0x44u, 0);
    sp -= 32;
    for (int i = 0; i < 8; i++)
        mem_write32(m, sp + (uint32_t)i * 4u, frame[i]);
    reg_write(m->mu, UC_ARM_REG_SP, sp);
    reg_write(m->mu, UC_ARM_REG_LR, EXC_RETURN_THREAD_MSP);
    reg_write(m->mu, UC_ARM_REG_PC, handler | 1u);
    /* ITSTATE is stacked with xPSR and must be clear while the handler runs. */
    reg_write(m->mu, UC_ARM_REG_XPSR, (xpsr & 0xF9FF0000u) | 0x01000000u | (uint32_t)irq);
    reg_write(m->mu, UC_ARM_REG_FPSCR, 0);
    m->in_exception = 1;
    return 1;
}

static void leave_exception(KfMachine *m)
{
    uint32_t sp = reg_read(m->mu, UC_ARM_REG_SP);
    uint32_t words[8];
    for (int i = 0; i < 8; i++)
        words[i] = mem_read32(m, sp + (uint32_t)i * 4u);
    sp += 32;
    for (int i = 0; i < 16; i++)
        reg_write(m->mu, UC_ARM_REG_S0 + i, mem_read32(m, sp + (uint32_t)i * 4u));
    reg_write(m->mu, UC_ARM_REG_FPSCR, mem_read32(m, sp + 0x40u));
    sp += 0x48u;
    if (words[7] & (1u << 9))
        sp += 4;
    reg_write(m->mu, UC_ARM_REG_R0, words[0]);
    reg_write(m->mu, UC_ARM_REG_R1, words[1]);
    reg_write(m->mu, UC_ARM_REG_R2, words[2]);
    reg_write(m->mu, UC_ARM_REG_R3, words[3]);
    reg_write(m->mu, UC_ARM_REG_R12, words[4]);
    reg_write(m->mu, UC_ARM_REG_LR, words[5]);
    reg_write(m->mu, UC_ARM_REG_PC, words[6] | 1u);
    reg_write(m->mu, UC_ARM_REG_XPSR, words[7] | 0x01000000u);
    reg_write(m->mu, UC_ARM_REG_SP, sp);
    m->in_exception = 0;
    m->pending_exc_return = 0;
}

static int exc_return_pending(KfMachine *m)
{
    return m->pending_exc_return ||
           ((reg_read(m->mu, UC_ARM_REG_PC) & 0xFFFFFF00u) == 0xFFFFFF00u);
}

static int insn_length(KfMachine *m, uint32_t pc)
{
    uint16_t half = 0;
    uc_mem_read(m->mu, pc, &half, 2);
    uint16_t top = half & 0xF800u;
    return (top == 0xE800u || top == 0xF000u || top == 0xF800u) ? 4 : 2;
}

static int emulate_vfp(KfMachine *m)
{
    uint32_t pc = kf_pc(m);
    int length = insn_length(m, pc);
    for (size_t i = 0; i < sizeof(CORE_REGS) / sizeof(CORE_REGS[0]); i++)
        reg_write(m->helper, CORE_REGS[i], reg_read(m->mu, CORE_REGS[i]));
    for (int i = 0; i < 16; i++) {
        uint64_t d = 0;
        uc_reg_read(m->mu, UC_ARM_REG_D0 + i, &d);
        uc_reg_write(m->helper, UC_ARM_REG_D0 + i, &d);
    }
    uint32_t cpacr = 0x00F00000u;
    uc_reg_write(m->helper, UC_ARM_REG_C1_C0_2, &cpacr);
    if (uc_emu_start(m->helper, (pc | 1u), pc + (uint32_t)length, 0, 1) != UC_ERR_OK)
        return 0;
    for (size_t i = 0; i < sizeof(CORE_REGS) / sizeof(CORE_REGS[0]); i++)
        reg_write(m->mu, CORE_REGS[i], reg_read(m->helper, CORE_REGS[i]));
    for (int i = 0; i < 16; i++) {
        uint64_t d = 0;
        uc_reg_read(m->helper, UC_ARM_REG_D0 + i, &d);
        uc_reg_write(m->mu, UC_ARM_REG_D0 + i, &d);
    }
    return 1;
}

static int emu_until(KfMachine *m, int count)
{
    int remaining = count;
    while (remaining > 0) {
        if (exc_return_pending(m))
            leave_exception(m);
        uint64_t start = reg_read(m->mu, UC_ARM_REG_PC) | 1u;
        uc_err err = uc_emu_start(m->mu, start, 0xFFFFFFFFu, 0, (size_t)remaining);
        if (err == UC_ERR_OK)
            return 0;
        if (exc_return_pending(m)) {
            m->pending_exc_return = 1;
            remaining = remaining / 2;
            if (remaining < 1)
                remaining = 1;
            continue;
        }
        if (spi_fast(m)) {
            remaining -= 1;
            if (remaining < 0)
                remaining = 0;
            continue;
        }
        if (emulate_vfp(m)) {
            remaining -= 1;
            if (remaining < 0)
                remaining = 0;
            continue;
        }
        char buf[160];
        snprintf(buf, sizeof(buf), "%s pc=0x%08x", uc_strerror(err), kf_pc(m));
        set_stop(m, buf);
        return -1;
    }
    return 0;
}

static uint16_t sidechain_adc(float sample)
{
    float uni = sample * 0.5f + 0.5f;
    if (uni < 0.f)
        uni = 0.f;
    if (uni > 1.f)
        uni = 1.f;
    return (uint16_t)(uni * 65535.f);
}

static void write_sidechain_mailbox(KfMachine *m)
{
    mem_write32(m, KF_SIDECHAIN_MAGIC_ADDR, KF_SIDECHAIN_MAGIC);
    for (int i = 0; i < KF_AUDIO_FRAMES; i++) {
        uint32_t bits;
        memcpy(&bits, &m->host_in3[i], sizeof(bits));
        mem_write32(m, KF_SIDECHAIN_BUF_ADDR + (uint32_t)i * 4u, bits);
    }
}

/* Where a DMA1 stream reads or writes memory. The addresses depend on how the
 * firmware was linked. 0 until the firmware starts the stream. */
static uint32_t dma_memory(KfMachine *m, int stream)
{
    return mem_read32(m, DMA1_BASE + 0x1Cu + (uint32_t)stream * 0x18u);
}

/* Streams 0 and 1 carry audio. Which one goes to the codec depends on the Seed. */
static uint32_t audio_buffer(KfMachine *m, int to_codec)
{
    uint32_t dir = (mem_read32(m, DMA1_BASE + 0x10u) >> 6) & 3u;
    return dma_memory(m, (dir == 1u) == (to_codec != 0) ? 0 : 1);
}

/* IN 3 is the only ADC1 channel. */
static void fill_adc(KfMachine *m)
{
    uint16_t sample = sidechain_adc(m->host_in3[0]);
    uint32_t buffer = dma_memory(m, 2);
    if (!buffer)
        return;
    uc_mem_write(m->mu, buffer, &sample, sizeof(sample));
}

static int dma_stream_enabled(KfMachine *m, int stream)
{
    uint32_t cr = mem_read32(m, DMA1_BASE + 0x10u + (uint32_t)stream * 0x18u);
    return (cr & 1u) != 0;
}

static int32_t float_to_sai(float x)
{
    if (x > 1.f)
        x = 1.f;
    if (x < -1.f)
        x = -1.f;
    /* RX words are 24-bit two's complement in the low bits for s242f. */
    return ((int32_t)(x * 8388607.f)) & 0xFFFFFF;
}

static float sai_to_float(int32_t word)
{
    /* TX words are f2s24 results, already sign-extended to 32 bits. */
    return (float)word / 8388607.f;
}

static void fill_audio_rx(KfMachine *m, uint32_t offset, int words)
{
    int32_t payload[96];
    if (m->use_host_audio) {
        for (int i = 0; i < words; i++)
            payload[i] = float_to_sai(m->host_in[i]);
    } else {
        int t = m->audio_callbacks;
        for (int i = 0; i < words; i++) {
            double sample = 0.2 * 8388607.0 *
                            sin(2.0 * 3.141592653589793 * (t * words + i) / 48.0);
            payload[i] = ((int32_t)sample) & 0xFFFFFF;
        }
    }
    uc_mem_write(m->mu, audio_buffer(m, 0) + offset * 4u, payload, (size_t)words * 4u);
}

static void capture_audio_tx(KfMachine *m, uint32_t offset, int words)
{
    int32_t raw[96];
    uc_mem_read(m->mu, audio_buffer(m, 1) + offset * 4u, raw, (size_t)words * 4u);
    if (m->use_host_audio) {
        for (int i = 0; i < words; i++)
            m->host_out[i] = sai_to_float(raw[i]);
    }
}

static void service_audio(KfMachine *m)
{
    if (!dma_stream_enabled(m, 1))
        return;
    int half = m->audio_phase & 1;
    int words = 96;
    uint32_t offset = half ? (uint32_t)words : 0;
    write_sidechain_mailbox(m);
    fill_audio_rx(m, offset, words);
    uint32_t lisr = mem_read32(m, DMA1_BASE);
    if (half == 0)
        lisr |= (1u << 10) | (1u << 4);
    else
        lisr |= (1u << 11) | (1u << 5);
    mem_write32(m, DMA1_BASE, lisr);
    if (enter_exception(m, IRQ_DMA1_STREAM1)) {
        m->audio_phase++;
        m->audio_callbacks++;
        m->pending_audio = 1;
        m->pending_audio_offset = offset;
        m->pending_audio_words = words;
    }
}

static int systick_enabled(KfMachine *m)
{
    return (mem_read32(m, SYST_CSR) & 0x3u) == 0x3u;
}

static void service_irqs(KfMachine *m)
{
    if (m->in_exception)
        return;
    fill_adc(m);
    if (systick_enabled(m) && enter_exception(m, IRQ_SYSTICK)) {
        if (m->booted)
            kf_encoders_tick(m->knobs);
        return;
    }
    service_audio(m);
}

static void reset_core(KfMachine *m)
{
    uint32_t sp = mem_read32(m, m->image.base);
    uint32_t reset = mem_read32(m, m->image.base + 4);
    reg_write(m->mu, UC_ARM_REG_SP, sp);
    reg_write(m->mu, UC_ARM_REG_PC, reset | 1u);
    reg_write(m->mu, UC_ARM_REG_XPSR, 0x01000000u);
    reg_write(m->mu, UC_ARM_REG_CONTROL, 0);
    reg_write(m->mu, UC_ARM_REG_PRIMASK, 0);
    mem_write32(m, SCB_VTOR, m->image.base);
    if (kf_image_bootloaded(&m->image))
        mem_write32(m, KF_BOOT_VERSION_ADDR, KF_BOOT_VERSION);
    mem_write32(m, SCB_CPACR, 0x00F00000u);
    uint32_t cpacr = 0x00F00000u;
    uc_reg_write(m->mu, UC_ARM_REG_C1_C0_2, &cpacr);
}

KfMachine *kf_create(void)
{
    KfMachine *m = calloc(1, sizeof(KfMachine));
    if (!m)
        return NULL;
    if (uc_open(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS, &m->mu) != UC_ERR_OK) {
        free(m);
        return NULL;
    }
    uc_ctl_set_cpu_model(m->mu, UC_CPU_ARM_CORTEX_M7);
    if (map_memory(m) != 0) {
        kf_destroy(m);
        return NULL;
    }
    if (uc_open(UC_ARCH_ARM, UC_MODE_THUMB, &m->helper) != UC_ERR_OK) {
        kf_destroy(m);
        return NULL;
    }
    uc_ctl_set_cpu_model(m->helper, UC_CPU_ARM_CORTEX_M7);
    for (int i = 0; i < m->ram_count; i++)
        uc_mem_map_ptr(m->helper, m->ram[i].base, m->ram[i].size, UC_PROT_ALL, m->ram[i].buf);
    uint32_t cpacr = 0x00F00000u;
    uc_reg_write(m->helper, UC_ARM_REG_C1_C0_2, &cpacr);

    uc_hook hook;
    uc_hook_add(m->mu, &hook, UC_HOOK_MEM_UNMAPPED, (void *)hook_unmapped, m, 1, 0);
    const uint32_t hook_ranges[][2] = {
        {TIM2_BASE, TIM2_BASE + 0x70u},
        {UART4_BASE, UART4_BASE + 0x30u},
        {SPI3_BASE, SPI3_BASE + 0x400u},
        {SPI1_BASE, SPI1_BASE + 0x400u},
        {DMA1_BASE, DMA1_BASE + 0x400u},
        {ADC1_BASE, ADC1_BASE + 0x400u},
        {SAI1_BASE, SAI1_BASE + 0x400u},
        {USB_HS_BASE, USB_HS_BASE + 0x2000u},
        {USB_FS_BASE, USB_FS_BASE + 0x2000u},
        {RNG_BASE, RNG_BASE + 0x100u},
        {FLASH_R_BASE, FLASH_R_BASE + 0x200u},
        {FMC_BANK5_6, FMC_BANK5_6 + 0x40u},
        {QSPI_BASE, QSPI_BASE + 0x40u},
        {SYSCFG_BASE, SYSCFG_BASE + 0x400u},
        {GPIO_BASE, GPIO_BASE + 0x2C00u},
        {RCC_BASE, RCC_BASE + 0x120u},
        {PWR_BASE, PWR_BASE + 0x40u},
        {PPB_BASE, PPB_BASE + PPB_SIZE - 1u},
    };
    for (size_t i = 0; i < sizeof(hook_ranges) / sizeof(hook_ranges[0]); i++) {
        uc_hook_add(m->mu, &hook, UC_HOOK_MEM_READ, (void *)hook_read, m,
                    hook_ranges[i][0], hook_ranges[i][1]);
        uc_hook_add(m->mu, &hook, UC_HOOK_MEM_WRITE, (void *)hook_write, m,
                    hook_ranges[i][0], hook_ranges[i][1]);
    }
    return m;
}

void kf_destroy(KfMachine *m)
{
    if (!m)
        return;
    if (m->helper)
        uc_close(m->helper);
    if (m->mu)
        uc_close(m->mu);
    for (int i = 0; i < m->ram_count; i++)
        free(m->ram[i].buf);
    free(m);
}

int kf_load(KfMachine *m, const uint8_t *data, size_t len)
{
    int rc = kf_image_probe(data, len, &m->image);
    if (rc != 0)
        ; /* reported below */
    else if (memcmp(data, "\x7f" "ELF", 4) == 0)
        rc = load_elf(m, data, len);
    else
        rc = load_bin(m, data, len);
    if (rc != 0) {
        set_stop(m, "failed to load firmware image");
        return -1;
    }
    reset_core(m);
    m->booted = 0;
    m->stop_reason[0] = 0;
    m->spi_fast_pc = find_spi_fast(m);
    if (m->spi_fast_pc && !m->spi_fast_hooked) {
        uc_hook_add(m->mu, &m->spi_fast_hook, UC_HOOK_CODE, (void *)hook_spi_fast, m,
                    m->spi_fast_pc, m->spi_fast_pc);
        m->spi_fast_hooked = 1;
    }
    return 0;
}

int kf_load_file(KfMachine *m, const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        set_stop(m, "failed to open firmware image");
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }
    long len = ftell(fp);
    rewind(fp);
    if (len <= 0) {
        fclose(fp);
        return -1;
    }
    uint8_t *data = malloc((size_t)len);
    if (!data) {
        fclose(fp);
        return -1;
    }
    size_t n = fread(data, 1, (size_t)len, fp);
    fclose(fp);
    int rc = kf_load(m, data, n);
    free(data);
    return rc;
}

void kf_turn_knob(KfMachine *m, int index, int counts)
{
    if (index >= 0 && index < KF_KNOBS)
        m->knobs[index].left += counts;
}

void kf_set_button(KfMachine *m, int index, int pressed)
{
    if (index >= 0 && index < 4)
        kf_switches_set(&m->switches, index, pressed);
}

void kf_press_knob(KfMachine *m, int index, int pressed)
{
    if (index >= 0 && index < KF_KNOBS)
        kf_switches_set(&m->switches, 4 + index, pressed);
}

void kf_set_footswitch(KfMachine *m, int index, int pressed)
{
    if (index >= 0 && index < 2)
        m->feet[index] = pressed ? 1 : 0;
}

void kf_set_sidechain(KfMachine *m, const float *samples, int frames)
{
    memset(m->host_in3, 0, sizeof(m->host_in3));
    if (!samples || frames <= 0)
        return;
    if (frames > KF_AUDIO_FRAMES)
        frames = KF_AUDIO_FRAMES;
    memcpy(m->host_in3, samples, (size_t)frames * sizeof(float));
}

/* A slice is far shorter than the chip's 480000 cycles per audio block. A long
 * audio callback must not use up the main loop's share of it. */
static int finish_exception(KfMachine *m)
{
    for (int left = HANDLER_INSNS; m->in_exception && left > 0; left -= HANDLER_STEP) {
        if (emu_until(m, HANDLER_STEP) != 0)
            return -1;
        if (exc_return_pending(m))
            leave_exception(m);
    }
    return 0;
}

int kf_run_slice(KfMachine *m, int slice_insns)
{
    if (emu_until(m, slice_insns) != 0)
        return -1;
    if (exc_return_pending(m))
        leave_exception(m);
    m->tim2_cnt = (m->tim2_cnt + 2000u) & 0xFFFFFFFFu;
    mem_write32(m, TIM2_BASE + 0x24, m->tim2_cnt);
    service_irqs(m);
    if (m->in_exception) {
        if (emu_until(m, slice_insns) != 0)
            return -1;
        if (exc_return_pending(m))
            leave_exception(m);
        if (finish_exception(m) != 0)
            return -1;
    }
    if (m->pending_audio && !m->in_exception) {
        capture_audio_tx(m, m->pending_audio_offset, m->pending_audio_words);
        m->pending_audio = 0;
    }
    if (!m->in_exception) {
        service_audio(m);
        if (m->in_exception) {
            if (emu_until(m, slice_insns) != 0)
                return -1;
            if (exc_return_pending(m))
                leave_exception(m);
            if (finish_exception(m) != 0)
                return -1;
        }
        if (m->pending_audio && !m->in_exception) {
            capture_audio_tx(m, m->pending_audio_offset, m->pending_audio_words);
            m->pending_audio = 0;
        }
    }
    return 0;
}

static int boot_ready_full(KfMachine *m)
{
    return m->audio_callbacks >= 8 && m->spi1_bytes > 153600 && kf_fb_nonzero(m) > 1000;
}

/* One color channel, 0..255, from the duty cycle of a timer output. */
static uint8_t pwm_level(KfMachine *m, uint32_t tim, int channel)
{
    uint32_t running = mem_read32(m, tim) & 1u;
    uint32_t enabled = (mem_read32(m, tim + 0x20u) >> ((channel - 1) * 4)) & 1u;
    if (!running || !enabled)
        return 0;
    uint64_t period = (uint64_t)mem_read32(m, tim + 0x2Cu) + 1u;
    uint64_t duty = mem_read32(m, tim + 0x34u + (uint32_t)(channel - 1) * 4u);
    uint64_t level = (duty * 255u + period / 2u) / period;
    return level > 255u ? 255u : (uint8_t)level;
}

static int boot_reached_init(KfMachine *m)
{
    /* hw.Init() always talks to the TFT on SPI1 and starts the ring PWM on TIM3.
     * Firmware from before the PWM rings sends them SPI3 data. */
    return (m->spi1_bytes > 0 && (m->spi3_bytes > 0 || (mem_read32(m, TIM3_BASE) & 1u))) || m->audio_callbacks > 0
           || kf_fb_nonzero(m) > 100;
}

int kf_boot(KfMachine *m)
{
    for (int i = 0; i < 4000; i++) {
        if (kf_run_slice(m, SLICE_INSNS) != 0)
            return -1;
        if (boot_ready_full(m)) {
            m->booted = 1;
            return 0;
        }
    }
    if (boot_reached_init(m)) {
        m->booted = 1;
        return 0;
    }
    set_stop(m, "boot timed out");
    return -1;
}

void kf_midi_in(KfMachine *m, const uint8_t *bytes, int count)
{
    for (int i = 0; i < count && m->midi_count < MIDI_QUEUE; i++)
        m->midi[(m->midi_first + m->midi_count++) % MIDI_QUEUE] = bytes[i];
}

int kf_run_audio_block(KfMachine *m, const float *in_lr, float *out_lr, int frames)
{
    if (frames != KF_AUDIO_FRAMES)
        return -1;
    if (!m->booted && kf_boot(m) != 0)
        return -1;
    m->use_host_audio = 1;
    memcpy(m->host_in, in_lr, sizeof(m->host_in));
    write_sidechain_mailbox(m);
    int start = m->audio_callbacks;
    for (int i = 0; i < 64; i++) {
        if (kf_run_slice(m, RUN_SLICE_INSNS) != 0)
            return -1;
        if (m->audio_callbacks > start) {
            memcpy(out_lr, m->host_out, sizeof(m->host_out));
            return 0;
        }
    }
    set_stop(m, "audio block timed out");
    return -1;
}

int kf_run_idle(KfMachine *m, int usec)
{
    int slices = usec / 250;
    if (slices < 1)
        slices = 1;
    for (int i = 0; i < slices; i++) {
        if (kf_run_slice(m, RUN_SLICE_INSNS) != 0)
            return -1;
    }
    return 0;
}

const uint16_t *kf_framebuffer(KfMachine *m)
{
    for (int i = 0; i < m->ram_count; i++) {
        if (m->ram[i].base == SDRAM_BASE)
            return (const uint16_t *)m->ram[i].buf;
    }
    return NULL;
}

void kf_leds(KfMachine *m, uint8_t *rgb, int nbytes)
{
    const uint8_t level[KF_RING_COUNT * 3] = {
        pwm_level(m, TIM3_BASE, 1), pwm_level(m, TIM3_BASE, 2), pwm_level(m, TIM3_BASE, 4),
        pwm_level(m, TIM5_BASE, 1), pwm_level(m, TIM5_BASE, 2), pwm_level(m, TIM5_BASE, 3),
    };
    memcpy(rgb, level, (size_t)(nbytes < (int)sizeof(level) ? nbytes : (int)sizeof(level)));
}

int kf_effect_index(KfMachine *m)
{
    return (int)(mem_read32(m, m->image.effect_index) & 0xFFu);
}

int kf_audio_callbacks(KfMachine *m)
{
    return m->audio_callbacks;
}

int kf_spi1_bytes(KfMachine *m)
{
    return m->spi1_bytes;
}

int kf_fb_nonzero(KfMachine *m)
{
    const uint16_t *fb = kf_framebuffer(m);
    if (!fb)
        return 0;
    int n = 0;
    for (int i = 0; i < KF_FB_PIXELS; i++) {
        if (fb[i])
            n++;
    }
    return n;
}

uint32_t kf_pc(KfMachine *m)
{
    return reg_read(m->mu, UC_ARM_REG_PC) & ~1u;
}

const char *kf_stop_reason(KfMachine *m)
{
    return m->stop_reason[0] ? m->stop_reason : NULL;
}

int kf_step(KfMachine *m, int count)
{
    if (count < 1)
        return 0;
    return emu_until(m, count);
}

void kf_regs(KfMachine *m, uint32_t r[16], uint32_t *xpsr, uint32_t *fpscr)
{
    for (int i = 0; i < 16; i++)
        r[i] = reg_read(m->mu, CORE_REGS[i]);
    r[15] &= ~1u;
    if (xpsr)
        *xpsr = reg_read(m->mu, UC_ARM_REG_XPSR);
    if (fpscr)
        *fpscr = reg_read(m->mu, UC_ARM_REG_FPSCR);
}

int kf_mem_read(KfMachine *m, uint32_t addr, void *dst, int size)
{
    return uc_mem_read(m->mu, addr, dst, (size_t)size) == UC_ERR_OK ? 0 : -1;
}

void kf_vfp_regs(KfMachine *m, uint64_t d[16], uint32_t *fpscr)
{
    for (int i = 0; i < 16; i++)
        uc_reg_read(m->mu, UC_ARM_REG_D0 + i, &d[i]);
    if (fpscr)
        *fpscr = reg_read(m->mu, UC_ARM_REG_FPSCR);
}
