#!/usr/bin/env python3
"""Native Cortex-M7 runner for Kickflasher firmware.

Loads the same ELF the Daisy would flash, then models the STM32H750
peripherals libDaisy waits on at boot. USB MIDI is stubbed enough for
Init() to return. No hardware is required.
"""

from __future__ import annotations

import argparse
import ctypes
import math
import struct
import sys
from pathlib import Path

from unicorn import (
    UC_ARCH_ARM,
    UC_HOOK_MEM_READ,
    UC_HOOK_MEM_UNMAPPED,
    UC_HOOK_MEM_WRITE,
    UC_MEM_FETCH_UNMAPPED,
    UC_MEM_READ_UNMAPPED,
    UC_MEM_WRITE_UNMAPPED,
    UC_MODE_MCLASS,
    UC_MODE_THUMB,
    UC_PROT_ALL,
    Uc,
    UcError,
)
from unicorn.arm_const import (
    UC_ARM_REG_C1_C0_2,
    UC_ARM_REG_CONTROL,
    UC_ARM_REG_D0,
    UC_ARM_REG_FPSCR,
    UC_ARM_REG_S0,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_PRIMASK,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_R4,
    UC_ARM_REG_R5,
    UC_ARM_REG_R6,
    UC_ARM_REG_R7,
    UC_ARM_REG_R8,
    UC_ARM_REG_R9,
    UC_ARM_REG_R10,
    UC_ARM_REG_R11,
    UC_ARM_REG_R12,
    UC_ARM_REG_SP,
    UC_ARM_REG_XPSR,
    UC_CPU_ARM_CORTEX_M7,
)

CORE_REGS = (
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_R4,
    UC_ARM_REG_R5,
    UC_ARM_REG_R6,
    UC_ARM_REG_R7,
    UC_ARM_REG_R8,
    UC_ARM_REG_R9,
    UC_ARM_REG_R10,
    UC_ARM_REG_R11,
    UC_ARM_REG_R12,
    UC_ARM_REG_SP,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_XPSR,
    UC_ARM_REG_FPSCR,
)

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_ELF = ROOT / "firmware" / "build" / "Kickflasher.elf"

FLASH_BASE = 0x08000000
FLASH_SIZE = 128 * 1024
ITCM_BASE = 0x00000000
ITCM_SIZE = 64 * 1024
DTCM_BASE = 0x20000000
DTCM_SIZE = 128 * 1024
AXI_BASE = 0x24000000
AXI_SIZE = 512 * 1024
D2_BASE = 0x30000000
D2_SIZE = 288 * 1024
D3_BASE = 0x38000000
D3_SIZE = 64 * 1024
BKPSRAM_BASE = 0x38800000
BKPSRAM_SIZE = 4 * 1024
SDRAM_BASE = 0xC0000000
SDRAM_SIZE = 64 * 1024 * 1024
QSPI_MEM_BASE = 0x90000000
QSPI_MEM_SIZE = 8 * 1024 * 1024

PPB_BASE = 0xE0000000
PPB_SIZE = 0x00100000

SYST_CSR = 0xE000E010
SYST_RVR = 0xE000E014
SYST_CVR = 0xE000E018
NVIC_ISER = 0xE000E100
NVIC_ICER = 0xE000E180
NVIC_ISPR = 0xE000E200
NVIC_ICPR = 0xE000E280
SCB_VTOR = 0xE000ED08
SCB_ICSR = 0xE000ED04
SCB_CPACR = 0xE000ED88
SCB_CFSR = 0xE000ED28
SCB_HFSR = 0xE000ED2C

RCC_BASE = 0x58024400
PWR_BASE = 0x58024800
FLASH_R_BASE = 0x52002000
FMC_BANK5_6 = 0x52004140
QSPI_BASE = 0x52005000
GPIO_BASE = 0x58020000
SPI1_BASE = 0x40013000
SPI3_BASE = 0x40003C00
TIM3_BASE = 0x40000400
TIM2_BASE = 0x40000000
DMA1_BASE = 0x40020000
ADC1_BASE = 0x40022000
SAI1_BASE = 0x40015800
USB_HS_BASE = 0x40040000
USB_FS_BASE = 0x40080000
RNG_BASE = 0x48021800
SYSCFG_BASE = 0x58000400
UART4_BASE = 0x40004C00

GPIO_IDR = 0x10
GPIO_ODR = 0x14
GPIO_BSRR = 0x18

SPI_CR1 = 0x00
SPI_CR2 = 0x04
SPI_SR = 0x14
SPI_IFCR = 0x18
SPI_TXDR = 0x20
SPI_RXDR = 0x30
SPI_SR_RXP = 1 << 0
SPI_SR_TXP = 1 << 1
SPI_SR_EOT = 1 << 3
SPI_SR_TXTF = 1 << 4

RCC_CR_HSION = 1 << 0
RCC_CR_HSIRDY = 1 << 2
RCC_CR_CSION = 1 << 7
RCC_CR_CSIRDY = 1 << 8
RCC_CR_HSI48ON = 1 << 12
RCC_CR_HSI48RDY = 1 << 13
RCC_CR_HSEON = 1 << 16
RCC_CR_HSERDY = 1 << 17
RCC_CR_PLL1ON = 1 << 24
RCC_CR_PLL1RDY = 1 << 25
RCC_CR_PLL2ON = 1 << 26
RCC_CR_PLL2RDY = 1 << 27
RCC_CR_PLL3ON = 1 << 28
RCC_CR_PLL3RDY = 1 << 29

EXC_RETURN_THREAD_MSP = 0xFFFFFFE9
IRQ_SYSTICK = 15
IRQ_DMA1_STREAM0 = 16 + 11
IRQ_DMA1_STREAM1 = 16 + 12

TFT_W = 320
TFT_H = 240
FB_ADDR = 0xC0000000
EFFECT_INDEX_ADDR = 0x240049d8

# Vector table of each kind of image: internal flash, BOOT_SRAM, BOOT_QSPI.
# The Daisy bootloader starts the last two and leaves its version in backup SRAM.
IMAGE_BASES = ((0x08000000, 0x08020000), (0x24000000, 0x24078000), (0x90040000, 0x90800000))
BOOT_VERSION_ADDR = 0x38800008
BOOT_VERSION = 3  # BootInfo::Version::v6_1

# Seed pin map used by the Kickflasher SDK.
PIN_BUTTONS = [(1, 12), (2, 11), (2, 9), (2, 8)]  # D0 D1 D3 D4
PIN_FEET = [(3, 2), (1, 6)]  # D5 D13
PIN_TFT_CS = (6, 10)  # D7 PG10
PIN_TFT_DC = (1, 7)  # D14 PB7
PIN_SEED3 = (7, 6)  # PH6 tied low on Seed 3


def u32(data: bytes, off: int = 0) -> int:
    return struct.unpack_from("<I", data, off)[0]


def align_up(value: int, align: int) -> int:
    return (value + align - 1) & ~(align - 1)


class ElfImage:
    def __init__(self, path: Path):
        self.path = path
        self.data = path.read_bytes()
        if self.data[:4] != b"\x7fELF" or self.data[4] != 1:
            raise SystemExit(f"{path} is not a 32-bit ELF")
        self.entry = u32(self.data, 24)
        phoff = u32(self.data, 28)
        phentsize = struct.unpack_from("<H", self.data, 42)[0]
        phnum = struct.unpack_from("<H", self.data, 44)[0]
        self.segments = []
        for i in range(phnum):
            off = phoff + i * phentsize
            p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = (
                struct.unpack_from("<IIIIIIII", self.data, off)
            )
            if p_type == 1:
                self.segments.append(
                    {
                        "offset": p_offset,
                        "vaddr": p_vaddr,
                        "paddr": p_paddr,
                        "filesz": p_filesz,
                        "memsz": p_memsz,
                    }
                )
        self.symbols = self._load_symbols()
        for begin, end in IMAGE_BASES:
            if begin <= self.entry < end:
                self.base = begin
                break
        else:
            raise SystemExit(f"{path} starts at 0x{self.entry:08x}, outside every known memory")

    def _load_symbols(self) -> dict[str, int]:
        shoff = u32(self.data, 32)
        shentsize = struct.unpack_from("<H", self.data, 46)[0]
        shnum = struct.unpack_from("<H", self.data, 48)[0]
        shstrndx = struct.unpack_from("<H", self.data, 50)[0]
        if shoff == 0 or shnum == 0:
            return {}
        sections = []
        for i in range(shnum):
            off = shoff + i * shentsize
            fields = struct.unpack_from("<IIIIIIIIII", self.data, off)
            sections.append(
                {
                    "name_off": fields[0],
                    "type": fields[1],
                    "offset": fields[4],
                    "size": fields[5],
                    "link": fields[6],
                    "entsize": fields[9],
                }
            )
        shstr = sections[shstrndx]
        strtab = self.data[shstr["offset"] : shstr["offset"] + shstr["size"]]

        def sec_name(sec):
            end = strtab.find(b"\x00", sec["name_off"])
            return strtab[sec["name_off"] : end].decode()

        symbols = {}
        for sec in sections:
            if sec_name(sec) != ".symtab" or sec["entsize"] == 0:
                continue
            linked = sections[sec["link"]]
            names = self.data[linked["offset"] : linked["offset"] + linked["size"]]
            count = sec["size"] // sec["entsize"]
            for i in range(count):
                off = sec["offset"] + i * sec["entsize"]
                st_name, st_value, st_size, st_info, st_other, st_shndx = (
                    struct.unpack_from("<IIIBBH", self.data, off)
                )
                if st_name == 0:
                    continue
                end = names.find(b"\x00", st_name)
                name = names[st_name:end].decode(errors="replace")
                symbols[name] = st_value
        return symbols


class KickflasherMachine:
    def __init__(self, elf: ElfImage, verbose: bool = False):
        self.elf = elf
        self.verbose = verbose
        self.mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        self.mu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M7)
        self.mapped = set()
        self.slices = 0
        self.insn_budget = 0
        self.tim2_cnt = 0
        self.audio_phase = 0
        self.audio_callbacks = 0
        self.audio_peak = 0
        self.spi_bytes = {SPI1_BASE: 0, SPI3_BASE: 0}
        self.tft_commands = []
        self.knobs = [0.35, 0.70, 1.00, 0.80]
        self.buttons = [False, False, False, False]
        self.feet = [False, False]
        self.in_exception = False
        self.pending_exc_return = False
        self.last_fault = None
        self.stop_reason = None
        self.nvic_iser = [0] * 8
        self.ram_blocks = []
        self.helper = None
        self.pending_audio_measure = None
        self._map_memory()
        self._init_vfp_helper()
        self._load_elf()
        self._install_hooks()
        self._reset_core()

    def log(self, msg: str) -> None:
        if self.verbose:
            print(msg, flush=True)

    def _map(self, base: int, size: int) -> None:
        size = align_up(size, 0x1000)
        key = (base, size)
        if key in self.mapped:
            return
        buf = (ctypes.c_char * size)()
        ptr = ctypes.addressof(buf)
        self.mu.mem_map_ptr(base, size, UC_PROT_ALL, ptr)
        if self.helper is not None:
            self.helper.mem_map_ptr(base, size, UC_PROT_ALL, ptr)
        self.ram_blocks.append((base, size, buf))
        self.mapped.add(key)

    def _init_vfp_helper(self) -> None:
        # Unicorn's M-class core executes the firmware, but it rejects the
        # double-precision VFP ops used by libm powf. A second Cortex-M7 in
        # plain Thumb mode shares RAM and steps those instructions.
        self.helper = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        self.helper.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M7)
        for base, size, buf in self.ram_blocks:
            self.helper.mem_map_ptr(base, size, UC_PROT_ALL, ctypes.addressof(buf))
        self.helper.reg_write(UC_ARM_REG_C1_C0_2, 0x00F00000)

    def _map_memory(self) -> None:
        for base, size in (
            (ITCM_BASE, ITCM_SIZE),
            (FLASH_BASE, FLASH_SIZE),
            (DTCM_BASE, DTCM_SIZE),
            (AXI_BASE, AXI_SIZE),
            (D2_BASE, D2_SIZE),
            (D3_BASE, D3_SIZE),
            (BKPSRAM_BASE, BKPSRAM_SIZE),
            (SDRAM_BASE, SDRAM_SIZE),
            (QSPI_MEM_BASE, QSPI_MEM_SIZE),
            (0x40000000, 0x00100000),
            (0x48020000, 0x00010000),
            (0x50000000, 0x00100000),
            (0x52000000, 0x00010000),
            (0x58000000, 0x00010000),
            (0x58020000, 0x00010000),
            (0x5C000000, 0x00010000),
            (PPB_BASE, PPB_SIZE),
        ):
            self._map(base, size)

    def _load_elf(self) -> None:
        for seg in self.elf.segments:
            vaddr = seg["vaddr"]
            memsz = seg["memsz"]
            filesz = seg["filesz"]
            if memsz == 0:
                continue
            payload = self.elf.data[seg["offset"] : seg["offset"] + filesz]
            if filesz:
                self.mu.mem_write(vaddr, payload)
                # Reset_Handler copies .data from the flash LMA, so keep that
                # image in flash as well as at the RAM VMA.
                if seg["paddr"] != vaddr:
                    self.mu.mem_write(seg["paddr"], payload)
            if memsz > filesz:
                self.mu.mem_write(vaddr + filesz, b"\x00" * (memsz - filesz))

    def _install_hooks(self) -> None:
        self.mu.hook_add(UC_HOOK_MEM_UNMAPPED, self._hook_unmapped)
        peri_ranges = (
            (0x40000000, 0x5FFFFFFF),
            (PPB_BASE, PPB_BASE + PPB_SIZE - 1),
        )
        for begin, end in peri_ranges:
            self.mu.hook_add(UC_HOOK_MEM_READ, self._hook_read, begin=begin, end=end)
            self.mu.hook_add(UC_HOOK_MEM_WRITE, self._hook_write, begin=begin, end=end)

    def _reset_core(self) -> None:
        sp = u32(self.mu.mem_read(self.elf.base, 4))
        reset = u32(self.mu.mem_read(self.elf.base + 4, 4))
        self.mu.reg_write(UC_ARM_REG_SP, sp)
        self.mu.reg_write(UC_ARM_REG_PC, reset | 1)
        self.mu.reg_write(UC_ARM_REG_XPSR, 0x01000000)
        self.mu.reg_write(UC_ARM_REG_CONTROL, 0)
        self.mu.reg_write(UC_ARM_REG_PRIMASK, 0)
        self._write32(SCB_VTOR, self.elf.base)
        if self.elf.base != FLASH_BASE:
            self._write32(BOOT_VERSION_ADDR, BOOT_VERSION)
        self._write32(SCB_CPACR, 0x00F00000)
        # Unicorn keeps its own CPACR; SystemInit also writes the SCB copy.
        self.mu.reg_write(UC_ARM_REG_C1_C0_2, 0x00F00000)
        self.log(f"reset sp=0x{sp:08x} pc=0x{reset:08x}")

    def _read32(self, addr: int) -> int:
        return u32(bytes(self.mu.mem_read(addr, 4)))

    def _write32(self, addr: int, value: int) -> None:
        self.mu.mem_write(addr, struct.pack("<I", value & 0xFFFFFFFF))

    def _hook_unmapped(self, uc, access, address, size, value, user):
        page = address & ~0xFFF
        try:
            if 0x40000000 <= address < 0x60000000 or 0xE0000000 <= address < 0xE0100000:
                self._map(page, 0x1000)
                self.log(f"mapped mmio page 0x{page:08x} for 0x{address:08x}")
                return True
        except UcError:
            return False
        kind = {
            UC_MEM_READ_UNMAPPED: "read",
            UC_MEM_WRITE_UNMAPPED: "write",
            UC_MEM_FETCH_UNMAPPED: "fetch",
        }.get(access, str(access))
        pc = uc.reg_read(UC_ARM_REG_PC)
        if access == UC_MEM_FETCH_UNMAPPED and (address & 0xFFFFFF00) == 0xFFFFFF00:
            self.pending_exc_return = True
            uc.emu_stop()
            return False
        self.last_fault = f"unmapped {kind} 0x{address:08x} size={size} pc=0x{pc:08x}"
        self.stop_reason = self.last_fault
        uc.emu_stop()
        return False

    def _hook_read(self, uc, access, address, size, value, user):
        aligned = address & ~3
        modeled = self._mmio_read(aligned)
        if modeled is not None:
            self._write32(aligned, modeled)

    def _hook_write(self, uc, access, address, size, value, user):
        self._mmio_write(address, size, value)

    def _mmio_read(self, addr: int) -> int | None:
        if RCC_BASE <= addr < RCC_BASE + 0x120:
            return self._read_rcc(addr)
        if PWR_BASE <= addr < PWR_BASE + 0x30:
            return self._read_pwr(addr)
        if FLASH_R_BASE <= addr < FLASH_R_BASE + 0x170:
            return self._read_flash(addr)
        if GPIO_BASE <= addr < GPIO_BASE + 0x2C00:
            return self._read_gpio(addr)
        if addr in (SPI1_BASE + SPI_SR, SPI3_BASE + SPI_SR):
            return SPI_SR_TXP | SPI_SR_EOT | SPI_SR_TXTF
        if addr in (SAI1_BASE + 0x18, SAI1_BASE + 0x38):
            return (self._read32(addr) & ~0x00070000) | 0x00030000
        if TIM2_BASE <= addr < TIM2_BASE + 0x70:
            return self._read_tim2(addr)
        if QSPI_BASE <= addr < QSPI_BASE + 0x34:
            return self._read_qspi(addr)
        if FMC_BANK5_6 <= addr < FMC_BANK5_6 + 0x20:
            return self._read32(addr) & ~0x20
        if ADC1_BASE <= addr < ADC1_BASE + 0xD0:
            return self._read_adc(addr)
        if self._usb_base(addr) is not None:
            return self._read_usb(addr)
        if RNG_BASE <= addr < RNG_BASE + 0x10:
            return self._read_rng(addr)
        if addr == UART4_BASE + 0x1C:
            return (1 << 22) | (1 << 21) | (1 << 7) | (1 << 6)
        if SYSCFG_BASE <= addr < SYSCFG_BASE + 0x400:
            if addr == SYSCFG_BASE + 0x20:
                return self._read32(addr) | (1 << 8)
        if addr == SYST_CVR:
            return 0
        if NVIC_ISER <= addr < NVIC_ISER + 0x20:
            return self.nvic_iser[(addr - NVIC_ISER) // 4]
        return None

    def _mmio_write(self, addr: int, size: int, value: int) -> None:
        if SPI1_BASE + SPI_TXDR <= addr < SPI1_BASE + SPI_TXDR + 4 or (
            SPI3_BASE + SPI_TXDR <= addr < SPI3_BASE + SPI_TXDR + 4
        ):
            base = SPI1_BASE if addr < SPI3_BASE + 0x1000 and addr >= SPI1_BASE else SPI3_BASE
            if SPI1_BASE <= addr < SPI1_BASE + 0x400:
                base = SPI1_BASE
            else:
                base = SPI3_BASE
            self._spi_tx(base, value & 0xFF)
        if GPIO_BASE <= addr < GPIO_BASE + 0x2C00:
            self._write_gpio(addr, size, value)
        usb_base = self._usb_base(addr)
        if usb_base is not None and (addr - usb_base) == 0x10:
            # Flush and core-reset bits are self-clearing.
            stored = self._read32(usb_base + 0x10)
            stored &= ~((1 << 0) | (1 << 4) | (1 << 5))
            stored |= 1 << 31
            self._write32(usb_base + 0x10, stored)
        if NVIC_ISER <= addr < NVIC_ISER + 0x20:
            idx = (addr - NVIC_ISER) // 4
            self.nvic_iser[idx] |= value
            self._write32(NVIC_ISER + idx * 4, self.nvic_iser[idx])
        elif NVIC_ICER <= addr < NVIC_ICER + 0x20:
            idx = (addr - NVIC_ICER) // 4
            self.nvic_iser[idx] &= ~value
            self._write32(NVIC_ISER + idx * 4, self.nvic_iser[idx])
        if DMA1_BASE + 8 <= addr < DMA1_BASE + 16:
            # LIFCR/HIFCR are write-1-to-clear.
            status = DMA1_BASE if addr < DMA1_BASE + 12 else DMA1_BASE + 4
            if addr in (DMA1_BASE + 8, DMA1_BASE + 12):
                current = self._read32(status)
                self._write32(status, current & ~value)
        if addr in (SPI1_BASE + SPI_IFCR, SPI3_BASE + SPI_IFCR):
            sr = (addr - SPI_IFCR) + SPI_SR
            self._write32(sr, self._read32(sr) & ~value)

    def _read_rcc(self, addr: int) -> int:
        val = self._read32(addr)
        off = addr - RCC_BASE
        if off == 0x00:
            if val & RCC_CR_HSION:
                val |= RCC_CR_HSIRDY
            else:
                val &= ~RCC_CR_HSIRDY
            if val & RCC_CR_CSION:
                val |= RCC_CR_CSIRDY
            else:
                val &= ~RCC_CR_CSIRDY
            if val & RCC_CR_HSI48ON:
                val |= RCC_CR_HSI48RDY
            else:
                val &= ~RCC_CR_HSI48RDY
            if val & RCC_CR_HSEON:
                val |= RCC_CR_HSERDY
            else:
                val &= ~RCC_CR_HSERDY
            if val & RCC_CR_PLL1ON:
                val |= RCC_CR_PLL1RDY
            else:
                val &= ~RCC_CR_PLL1RDY
            if val & RCC_CR_PLL2ON:
                val |= RCC_CR_PLL2RDY
            else:
                val &= ~RCC_CR_PLL2RDY
            if val & RCC_CR_PLL3ON:
                val |= RCC_CR_PLL3RDY
            else:
                val &= ~RCC_CR_PLL3RDY
        elif off == 0x10:
            sw = val & 0x7
            val = (val & ~0x38) | (sw << 3)
        return val

    def _read_pwr(self, addr: int) -> int:
        val = self._read32(addr)
        off = addr - PWR_BASE
        if off == 0x04:
            val |= 1 << 13  # ACTVOSRDY
        elif off == 0x18:
            val |= 1 << 13  # VOSRDY
        return val

    def _read_flash(self, addr: int) -> int:
        val = self._read32(addr)
        off = addr - FLASH_R_BASE
        if off in (0x10, 0x110):
            val &= ~0x7  # BSY/WBNE/QW clear
        return val

    def _gpio_index(self, addr: int) -> tuple[int, int]:
        port = (addr - GPIO_BASE) // 0x400
        off = (addr - GPIO_BASE) % 0x400
        return port, off

    def _pin_level(self, port: int, pin: int) -> int:
        if (port, pin) == PIN_SEED3:
            return 0
        for i, loc in enumerate(PIN_BUTTONS):
            if loc == (port, pin):
                return 0 if self.buttons[i] else 1
        for i, loc in enumerate(PIN_FEET):
            if loc == (port, pin):
                return 0 if self.feet[i] else 1
        moder = self._read32(GPIO_BASE + port * 0x400)
        mode = (moder >> (pin * 2)) & 0x3
        if mode == 0:
            # Inputs with the SDK pull-ups read high unless tied low.
            return 1
        odr = self._read32(GPIO_BASE + port * 0x400 + GPIO_ODR)
        return (odr >> pin) & 1

    def _read_gpio(self, addr: int) -> int:
        port, off = self._gpio_index(addr)
        if off != GPIO_IDR:
            return self._read32(addr & ~3)
        idr = 0
        for pin in range(16):
            if self._pin_level(port, pin):
                idr |= 1 << pin
        return idr

    def _write_gpio(self, addr: int, size: int, value: int) -> None:
        port, off = self._gpio_index(addr)
        if off != GPIO_BSRR:
            return
        odr_addr = GPIO_BASE + port * 0x400 + GPIO_ODR
        odr = self._read32(odr_addr)
        set_mask = value & 0xFFFF
        reset_mask = (value >> 16) & 0xFFFF
        odr |= set_mask
        odr &= ~reset_mask
        self._write32(odr_addr, odr)

    def _cs_low(self) -> bool:
        port, pin = PIN_TFT_CS
        odr = self._read32(GPIO_BASE + port * 0x400 + GPIO_ODR)
        return ((odr >> pin) & 1) == 0

    def _dc_high(self) -> bool:
        port, pin = PIN_TFT_DC
        odr = self._read32(GPIO_BASE + port * 0x400 + GPIO_ODR)
        return ((odr >> pin) & 1) == 1

    def _spi_tx(self, base: int, byte: int) -> None:
        self.spi_bytes[base] += 1
        if base == SPI1_BASE and self._cs_low() and not self._dc_high():
            self.tft_commands.append(byte)

    def _read_tim2(self, addr: int) -> int:
        if addr == TIM2_BASE + 0x24:
            self.tim2_cnt = (self.tim2_cnt + 1000) & 0xFFFFFFFF
            return self.tim2_cnt
        return self._read32(addr)

    def _read_qspi(self, addr: int) -> int:
        off = addr - QSPI_BASE
        if off == 0x08:
            # BUSY clear, TCF/FTF/SMF set.
            return (self._read32(addr) | 0x0E) & ~0x20
        if off == 0x20:
            # Status register reads: WEL set, WIP clear.
            return 0x02
        return self._read32(addr)

    def _read_adc(self, addr: int) -> int:
        off = addr - ADC1_BASE
        val = self._read32(addr)
        if off == 0x00:
            val |= 1 << 0  # ADRDY
            val &= ~(1 << 8)  # not busy-looking
        elif off == 0x08:
            val &= ~((1 << 31) | (1 << 0) | (1 << 1) | (1 << 2) | (1 << 3))
            # ADCAL/ADEN/ADDIS/ADSTART/ADSTP self-clear when ready.
            val |= 1 << 0  # leave ADEN set after enable; HAL checks ADRDY
        return val

    def _usb_base(self, addr: int) -> int | None:
        if USB_HS_BASE <= addr < USB_HS_BASE + 0x2000:
            return USB_HS_BASE
        if USB_FS_BASE <= addr < USB_FS_BASE + 0x2000:
            return USB_FS_BASE
        return None

    def _read_usb(self, addr: int) -> int:
        base = self._usb_base(addr)
        off = addr - base
        val = self._read32(addr)
        if off == 0x10:
            # GRSTCTL: AHB idle; flush/reset bits read back clear.
            val |= 1 << 31
            val &= ~((1 << 0) | (1 << 4) | (1 << 5))
        elif off == 0x14:
            # Device mode: CMOD clear.
            val &= ~1
        return val

    def _read_rng(self, addr: int) -> int:
        off = addr - RNG_BASE
        if off == 0x04:
            return self._read32(addr) | 1  # DRDY
        if off == 0x08:
            return 0xA5A5A5A5
        return self._read32(addr)

    def _systick_enabled(self) -> bool:
        csr = self._read32(SYST_CSR)
        return (csr & 0x3) == 0x3

    def _irq_enabled(self, irq: int) -> bool:
        if irq < 16:
            return True
        ext = irq - 16
        return bool(self.nvic_iser[ext // 32] & (1 << (ext % 32)))

    def _vector(self, irq: int) -> int:
        vtor = self._read32(SCB_VTOR) or self.elf.base
        return self._read32(vtor + irq * 4)

    def _enter_exception(self, irq: int) -> bool:
        if self.in_exception:
            return False
        if self.mu.reg_read(UC_ARM_REG_PRIMASK) & 1:
            return False
        if irq >= 16 and not self._irq_enabled(irq):
            return False
        handler = self._vector(irq)
        if handler == 0:
            return False
        sp = self.mu.reg_read(UC_ARM_REG_SP)
        xpsr = self.mu.reg_read(UC_ARM_REG_XPSR)
        pc = self.mu.reg_read(UC_ARM_REG_PC)
        frame = [
            self.mu.reg_read(UC_ARM_REG_R0),
            self.mu.reg_read(UC_ARM_REG_R1),
            self.mu.reg_read(UC_ARM_REG_R2),
            self.mu.reg_read(UC_ARM_REG_R3),
            self.mu.reg_read(UC_ARM_REG_R12),
            self.mu.reg_read(UC_ARM_REG_LR),
            pc & ~1,
            xpsr,
        ]
        sregs = [self.mu.reg_read(UC_ARM_REG_S0 + i) for i in range(16)]
        fpscr = self.mu.reg_read(UC_ARM_REG_FPSCR)
        if sp & 4:
            sp -= 4
            frame[7] |= 1 << 9
        # Cortex-M7 stacks S0-S15 and FPSCR above the integer frame.
        sp -= 0x48
        for i, word in enumerate(sregs):
            self._write32(sp + i * 4, word)
        self._write32(sp + 0x40, fpscr)
        self._write32(sp + 0x44, 0)
        sp -= 32
        for i, word in enumerate(frame):
            self._write32(sp + i * 4, word)
        self.mu.reg_write(UC_ARM_REG_SP, sp)
        self.mu.reg_write(UC_ARM_REG_LR, EXC_RETURN_THREAD_MSP)
        self.mu.reg_write(UC_ARM_REG_PC, handler | 1)
        self.mu.reg_write(UC_ARM_REG_XPSR, (xpsr & 0xFF000000) | irq)
        self.mu.reg_write(UC_ARM_REG_FPSCR, 0)
        self.in_exception = True
        return True

    def _leave_exception(self) -> None:
        sp = self.mu.reg_read(UC_ARM_REG_SP)
        words = [self._read32(sp + i * 4) for i in range(8)]
        sp += 32
        for i in range(16):
            self.mu.reg_write(UC_ARM_REG_S0 + i, self._read32(sp + i * 4))
        self.mu.reg_write(UC_ARM_REG_FPSCR, self._read32(sp + 0x40))
        sp += 0x48
        if words[7] & (1 << 9):
            sp += 4
        self.mu.reg_write(UC_ARM_REG_R0, words[0])
        self.mu.reg_write(UC_ARM_REG_R1, words[1])
        self.mu.reg_write(UC_ARM_REG_R2, words[2])
        self.mu.reg_write(UC_ARM_REG_R3, words[3])
        self.mu.reg_write(UC_ARM_REG_R12, words[4])
        self.mu.reg_write(UC_ARM_REG_LR, words[5])
        self.mu.reg_write(UC_ARM_REG_PC, words[6] | 1)
        self.mu.reg_write(UC_ARM_REG_XPSR, words[7] | 0x01000000)
        self.mu.reg_write(UC_ARM_REG_SP, sp)
        self.in_exception = False
        self.pending_exc_return = False

    def _dma_stream_enabled(self, stream: int) -> bool:
        cr = self._read32(DMA1_BASE + 0x10 + stream * 0x18)
        return bool(cr & 1)

    def _dma_memory(self, stream: int) -> int:
        """Where a DMA1 stream reads or writes memory. 0 until it is started."""
        return self._read32(DMA1_BASE + 0x1C + stream * 0x18)

    def _audio_buffer(self, to_codec: bool) -> int:
        # Streams 0 and 1 carry audio. Which one goes to the codec depends on the Seed.
        direction = (self._read32(DMA1_BASE + 0x10) >> 6) & 3
        return self._dma_memory(0 if (direction == 1) == to_codec else 1)

    def _fill_adc(self) -> None:
        buffer = self._dma_memory(2)
        if not buffer:
            return
        samples = []
        for knob in self.knobs:
            samples.append(int(max(0.0, min(1.0, knob)) * 65535) & 0xFFFF)
        # Fifth channel is IN 3. Mid-scale is silence until a host feeds it.
        samples.append(32768)
        blob = b"".join(struct.pack("<H", s) for s in samples)
        self.mu.mem_write(buffer, blob)

    def _audio_block_words(self) -> int:
        # 48 frames * 2 channels.
        return 96

    def _service_audio(self) -> None:
        if not self._dma_stream_enabled(1):
            return
        half = self.audio_phase & 1
        words = self._audio_block_words()
        offset = 0 if half == 0 else words
        rx = self._audio_buffer(False) + offset * 4
        # 24-bit samples in the low bits of each 32-bit slot, matching libDaisy.
        payload = bytearray()
        t = self.audio_callbacks
        for i in range(words):
            sample = int(0.2 * 8388607 * math.sin(2 * math.pi * (t * words + i) / 48.0))
            payload += struct.pack("<i", sample & 0xFFFFFF)
        self.mu.mem_write(rx, bytes(payload))
        lisr = self._read32(DMA1_BASE)
        if half == 0:
            lisr |= (1 << 10) | (1 << 4)  # HTIF1, HTIF0
        else:
            lisr |= (1 << 11) | (1 << 5)  # TCIF1, TCIF0
        self._write32(DMA1_BASE, lisr)
        if self._enter_exception(IRQ_DMA1_STREAM1):
            self.audio_phase += 1
            self.audio_callbacks += 1
            self.pending_audio_measure = (offset, words)

    def _measure_audio(self, offset: int, words: int) -> None:
        raw = bytes(self.mu.mem_read(self._audio_buffer(True) + offset * 4, words * 4))
        peak = 0
        for i in range(words):
            sample = struct.unpack_from("<i", raw, i * 4)[0]
            peak = max(peak, abs(sample))
        self.audio_peak = max(self.audio_peak, peak)

    def _service_irqs(self) -> None:
        if self.in_exception:
            return
        self._fill_adc()
        if self._systick_enabled() and self._enter_exception(IRQ_SYSTICK):
            return
        self._service_audio()

    def pc(self) -> int:
        return self.mu.reg_read(UC_ARM_REG_PC) & ~1

    def _exc_return_pending(self) -> bool:
        return self.pending_exc_return or (
            (self.mu.reg_read(UC_ARM_REG_PC) & 0xFFFFFF00) == 0xFFFFFF00
        )

    def _emu_until(self, count: int) -> None:
        remaining = count
        while remaining > 0:
            if self._exc_return_pending():
                self._leave_exception()
            start = self.mu.reg_read(UC_ARM_REG_PC) | 1
            try:
                self.mu.emu_start(start, 0xFFFFFFFF, count=remaining)
                return
            except UcError as exc:
                if self._exc_return_pending():
                    self.pending_exc_return = True
                    remaining = max(remaining // 2, 1)
                    continue
                if self._emulate_vfp_instruction():
                    remaining = max(remaining - 1, 0)
                    continue
                pc = self.pc()
                self.last_fault = f"{exc} pc=0x{pc:08x}"
                self.stop_reason = self.last_fault
                raise

    def _insn_length(self, pc: int) -> int:
        half = struct.unpack_from("<H", bytes(self.mu.mem_read(pc, 2)))[0]
        if (half & 0xF800) in (0xE800, 0xF000, 0xF800):
            return 4
        return 2

    def _emulate_vfp_instruction(self) -> bool:
        pc = self.pc()
        length = self._insn_length(pc)
        for reg in CORE_REGS:
            self.helper.reg_write(reg, self.mu.reg_read(reg))
        for i in range(16):
            self.helper.reg_write(UC_ARM_REG_D0 + i, self.mu.reg_read(UC_ARM_REG_D0 + i))
        self.helper.reg_write(UC_ARM_REG_C1_C0_2, 0x00F00000)
        try:
            self.helper.emu_start(pc | 1, pc + length, count=1)
        except UcError:
            return False
        for reg in CORE_REGS:
            self.mu.reg_write(reg, self.helper.reg_read(reg))
        for i in range(16):
            self.mu.reg_write(UC_ARM_REG_D0 + i, self.helper.reg_read(UC_ARM_REG_D0 + i))
        self.log(f"emulated vfp at 0x{pc:08x}")
        return True

    def _finish_exception(self) -> None:
        # See finish_exception in kf_emu.c.
        left = 480000
        while self.in_exception and left > 0:
            self._emu_until(4000)
            if self._exc_return_pending():
                self._leave_exception()
            left -= 4000

    def run_slice(self, count: int = 80000) -> None:
        self._emu_until(count)
        if self._exc_return_pending():
            self._leave_exception()
        self.slices += 1
        self.tim2_cnt = (self.tim2_cnt + 2000) & 0xFFFFFFFF
        self._write32(TIM2_BASE + 0x24, self.tim2_cnt)
        self._service_irqs()
        # Let the handler run before the next timed slice of thread code.
        if self.in_exception:
            self._emu_until(count)
            if self._exc_return_pending():
                self._leave_exception()
            self._finish_exception()
        if self.pending_audio_measure and not self.in_exception:
            self._measure_audio(*self.pending_audio_measure)
            self.pending_audio_measure = None
        if not self.in_exception:
            self._service_audio()
            if self.in_exception:
                self._emu_until(count)
                if self._exc_return_pending():
                    self._leave_exception()
                self._finish_exception()
            if self.pending_audio_measure and not self.in_exception:
                self._measure_audio(*self.pending_audio_measure)
                self.pending_audio_measure = None

    def framebuffer_stats(self) -> dict:
        raw = bytes(self.mu.mem_read(FB_ADDR, TFT_W * TFT_H * 2))
        nonzero = 0
        colors = set()
        for i in range(0, len(raw), 2):
            pix = raw[i] | (raw[i + 1] << 8)
            if pix:
                nonzero += 1
            if len(colors) < 32:
                colors.add(pix)
        return {"nonzero": nonzero, "unique_sample": len(colors), "bytes": raw}

    def write_ppm(self, path: Path) -> None:
        raw = bytes(self.mu.mem_read(FB_ADDR, TFT_W * TFT_H * 2))
        out = bytearray()
        for i in range(0, len(raw), 2):
            pix = raw[i] | (raw[i + 1] << 8)
            r = ((pix >> 11) & 0x1F) * 255 // 31
            g = ((pix >> 5) & 0x3F) * 255 // 63
            b = (pix & 0x1F) * 255 // 31
            out += bytes((r, g, b))
        path.write_bytes(f"P6\n{TFT_W} {TFT_H}\n255\n".encode() + out)

    def snapshot(self) -> dict:
        fb = self.framebuffer_stats()
        effect = self._read32(self.elf.symbols.get("_ZL12effect_index", EFFECT_INDEX_ADDR)) & 0xFF
        return {
            "pc": self.pc(),
            "slices": self.slices,
            "spi1_bytes": self.spi_bytes[SPI1_BASE],
            "spi3_bytes": self.spi_bytes[SPI3_BASE],
            "ring_pwm": self._read32(TIM3_BASE) & 1,
            "tft_commands": self.tft_commands[:16],
            "fb_nonzero": fb["nonzero"],
            "audio_callbacks": self.audio_callbacks,
            "audio_peak": self.audio_peak,
            "effect_index": effect,
            "fault": self.last_fault,
        }


def run(args: argparse.Namespace) -> int:
    elf = ElfImage(Path(args.elf))
    machine = KickflasherMachine(elf, verbose=args.verbose)
    hardfault = elf.symbols.get("HardFault_Handler", 0) & ~1
    main = elf.symbols.get("main", 0) & ~1
    last_pc = None
    stuck = 0
    target_slices = args.slices
    try:
        for i in range(target_slices):
            machine.run_slice(args.slice_insns)
            pc = machine.pc()
            if hardfault and pc == hardfault:
                machine.stop_reason = f"HardFault_Handler pc=0x{pc:08x}"
                break
            if pc == last_pc:
                stuck += 1
            else:
                stuck = 0
            last_pc = pc
            if args.verbose and i % 50 == 0:
                snap = machine.snapshot()
                print(
                    f"slice {i} pc=0x{pc:08x} spi1={snap['spi1_bytes']} "
                    f"fb={snap['fb_nonzero']} audio={snap['audio_callbacks']}",
                    flush=True,
                )
            if (
                stuck > 400
                and machine.audio_callbacks == 0
                and machine.spi_bytes[SPI1_BASE] == 0
                and machine.spi_bytes[SPI3_BASE] == 0
            ):
                machine.stop_reason = f"stuck at pc=0x{pc:08x}"
                break
            if (
                machine.audio_callbacks >= args.audio_blocks
                and machine.spi_bytes[SPI1_BASE] > 153600
                and machine.framebuffer_stats()["nonzero"] > 1000
            ):
                break
    except UcError:
        pass

    snap = machine.snapshot()
    print(f"pc=0x{snap['pc']:08x} slices={snap['slices']}")
    print(f"spi1_bytes={snap['spi1_bytes']} ring_pwm={snap['ring_pwm']}")
    print(f"tft_commands={[hex(c) for c in snap['tft_commands']]}")
    print(f"framebuffer_nonzero={snap['fb_nonzero']}")
    print(f"audio_callbacks={snap['audio_callbacks']} audio_peak={snap['audio_peak']}")
    print(f"effect_index={snap['effect_index']}")
    if main:
        print(f"main=0x{main:08x}")
    if machine.stop_reason:
        print(f"stop={machine.stop_reason}")
        cfsr = machine._read32(SCB_CFSR)
        hfsr = machine._read32(SCB_HFSR)
        print(f"cfsr=0x{cfsr:08x} hfsr=0x{hfsr:08x}")
    if args.ppm:
        machine.write_ppm(Path(args.ppm))
        print(f"wrote {args.ppm}")
    reached_init = (
        (snap["spi1_bytes"] > 0 and (snap["spi3_bytes"] > 0 or snap["ring_pwm"]))
        or snap["audio_callbacks"] > 0
        or snap["fb_nonzero"] > 100
    )
    ok = reached_init and machine.stop_reason is None
    return 0 if ok else 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", default=str(DEFAULT_ELF))
    parser.add_argument("--slices", type=int, default=4000)
    parser.add_argument("--slice-insns", type=int, default=80000)
    parser.add_argument("--audio-blocks", type=int, default=8)
    parser.add_argument("--ppm", default="")
    parser.add_argument("-v", "--verbose", action="store_true")
    args = parser.parse_args()
    return run(args)


if __name__ == "__main__":
    sys.exit(main())
