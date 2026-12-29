/* Browser/Node Kickflasher machine on unicorn.js.
 * Same boot model as emu/kf_emu.py and emu/kf_emu.c.
 */

const FLASH_BASE = 0x08000000;
const FLASH_SIZE = 128 * 1024;
const SDRAM_BASE = 0xc0000000;
const PPB_BASE = 0xe0000000;
const PPB_SIZE = 0x00100000;
const SYST_CSR = 0xe000e010;
const SYST_CVR = 0xe000e018;
const NVIC_ISER = 0xe000e100;
const NVIC_ICER = 0xe000e180;
const SCB_VTOR = 0xe000ed08;
const SCB_CPACR = 0xe000ed88;
const RCC_BASE = 0x58024400;
const PWR_BASE = 0x58024800;
const FLASH_R_BASE = 0x52002000;
const FMC_BANK5_6 = 0x52004140;
const QSPI_BASE = 0x52005000;
const GPIO_BASE = 0x58020000;
const SPI1_BASE = 0x40013000;
const SPI3_BASE = 0x40003c00;
const TIM3_BASE = 0x40000400;
const TIM2_BASE = 0x40000000;
const DMA1_BASE = 0x40020000;
const ADC1_BASE = 0x40022000;
const SAI1_BASE = 0x40015800;
const USB_HS_BASE = 0x40040000;
const USB_FS_BASE = 0x40080000;
const RNG_BASE = 0x48021800;
const SYSCFG_BASE = 0x58000400;
const GPIO_IDR = 0x10;
const GPIO_ODR = 0x14;
const GPIO_BSRR = 0x18;
const SPI_SR = 0x14;
const SPI_IFCR = 0x18;
const SPI_TXDR = 0x20;
const FB_ADDR = 0xc0000000;
const EFFECT_INDEX_ADDR = 0x240007b8;
const TFT_W = 320;
const TFT_H = 240;
const PIN_BUTTONS = [[1, 12], [2, 11], [2, 9], [2, 8]];
const PIN_FEET = [[3, 2], [1, 6]];
const PIN_SEED3 = [7, 6];
const CORE_REGS = [
  "R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7",
  "R8", "R9", "R10", "R11", "R12", "SP", "LR", "PC", "XPSR", "FPSCR",
];

function u32(n) {
  return n >>> 0;
}

function addrNum(addr) {
  return typeof addr === "bigint" ? Number(addr) : Number(addr) >>> 0;
}

function pageOf(addr) {
  return (addrNum(addr) & 0xfffff000) >>> 0;
}

export class KfMachine {
  constructor(uc) {
    this.uc = uc;
    this.mu = new uc.Unicorn(uc.ARCH_ARM, uc.MODE_THUMB | uc.MODE_MCLASS);
    this.helper = null;
    this.nvicIser = new Uint32Array(8);
    this.tim2Cnt = 0;
    this.audioPhase = 0;
    this.audioCallbacks = 0;
    this.spi1Bytes = 0;
    this.spi3Bytes = 0;
    this.knobs = [0.35, 0.70, 1.00, 0.80];
    this.buttons = [false, false, false, false];
    this.feet = [false, false];
    this.inException = false;
    this.pendingExcReturn = false;
    this.pendingAudio = null;
    this.hostIn = null;
    this.hostOut = new Float32Array(96);
    this.stopReason = null;
    this.booted = false;
    this.vfpCount = 0;
    this.mapped = [];
    this.mapMemory();
    this.initHelper();
    this.installHooks();
  }

  map(base, size) {
    size = (size + 0xfff) & ~0xfff;
    this.mu.mem_map(base >>> 0, size >>> 0, this.uc.PROT_ALL);
    if (this.helper) {
      try {
        this.helper.mem_map(base >>> 0, size >>> 0, this.uc.PROT_ALL);
      } catch {
        // Helper may already have this page from init.
      }
    }
    this.mapped.push([base >>> 0, size >>> 0]);
  }

  mapMemory() {
    const regions = [
      [0x00000000, 64 * 1024],
      [FLASH_BASE, FLASH_SIZE],
      [0x20000000, 128 * 1024],
      [0x24000000, 512 * 1024],
      [0x30000000, 288 * 1024],
      [0x38000000, 64 * 1024],
      [0x38800000, 4 * 1024],
      [SDRAM_BASE, 64 * 1024 * 1024],
      [0x90000000, 8 * 1024 * 1024],
      [0x40000000, 0x00100000],
      [0x48020000, 0x00010000],
      [0x50000000, 0x00100000],
      [0x52000000, 0x00010000],
      [0x58000000, 0x00010000],
      [0x58020000, 0x00010000],
      [0x5c000000, 0x00010000],
      [PPB_BASE, PPB_SIZE],
    ];
    for (const [base, size] of regions) this.map(base, size);
  }

  initHelper() {
    this.helper = new this.uc.Unicorn(this.uc.ARCH_ARM, this.uc.MODE_THUMB);
    for (const [begin, size] of this.mapped) {
      this.helper.mem_map(begin, size, this.uc.PROT_ALL);
    }
    this.helper.reg_write_i32(this.uc.ARM_REG_C1_C0_2, 0x00f00000);
  }

  vfpSyncRanges() {
    const ranges = [];
    const seen = new Set();
    const addPage = (addr) => {
      const page = pageOf(addr);
      for (const delta of [0, 0x1000]) {
        const candidate = (page + delta) >>> 0;
        if (seen.has(candidate)) continue;
        for (const [begin, size] of this.mapped) {
          if (candidate >= begin && candidate + 0x1000 <= begin + size) {
            seen.add(candidate);
            ranges.push([candidate, 0x1000]);
            break;
          }
        }
      }
    };
    addPage(this.pc());
    addPage(this.mu.reg_read_i32(this.uc.ARM_REG_SP));
    for (const name of CORE_REGS) {
      if (name === "XPSR" || name === "FPSCR") continue;
      addPage(this.mu.reg_read_i32(this.uc[`ARM_REG_${name}`]));
    }
    return ranges;
  }

  syncHelperMemory() {
    for (const [begin, size] of this.vfpSyncRanges()) {
      let data;
      try {
        data = this.mu.mem_read(begin, size);
      } catch (err) {
        throw new Error(`vfp sync read 0x${begin.toString(16)}+${size}: ${err}`);
      }
      this.helper.mem_write(begin, data);
    }
  }

  syncMainMemoryFromHelper() {
    for (const [begin, size] of this.vfpSyncRanges()) {
      this.mu.mem_write(begin, this.helper.mem_read(begin, size));
    }
  }

  installHooks() {
    const self = this;
    this.mu.hook_add(this.uc.HOOK_MEM_UNMAPPED, (...args) => {
      return self.hookUnmapped(args[2], args[1], args);
    }, 0, 1, 0);
    const ranges = [
      [TIM2_BASE, TIM2_BASE + 0x70],
      [SPI3_BASE, SPI3_BASE + 0x400],
      [SPI1_BASE, SPI1_BASE + 0x400],
      [DMA1_BASE, DMA1_BASE + 0x400],
      [ADC1_BASE, ADC1_BASE + 0x400],
      [SAI1_BASE, SAI1_BASE + 0x400],
      [USB_HS_BASE, USB_HS_BASE + 0x2000],
      [USB_FS_BASE, USB_FS_BASE + 0x2000],
      [RNG_BASE, RNG_BASE + 0x100],
      [FLASH_R_BASE, FLASH_R_BASE + 0x200],
      [FMC_BANK5_6, FMC_BANK5_6 + 0x40],
      [QSPI_BASE, QSPI_BASE + 0x40],
      [SYSCFG_BASE, SYSCFG_BASE + 0x400],
      [GPIO_BASE, GPIO_BASE + 0x2c00],
      [RCC_BASE, RCC_BASE + 0x120],
      [PWR_BASE, PWR_BASE + 0x40],
      [PPB_BASE, PPB_BASE + PPB_SIZE - 1],
    ];
    for (const [begin, end] of ranges) {
      this.mu.hook_add(this.uc.HOOK_MEM_READ, (...args) => {
        const aligned = (addrNum(args[2]) & 0xfffffffc) >>> 0;
        const modeled = self.mmioRead(aligned);
        if (modeled !== null) self.write32(aligned, modeled);
      }, 0, begin, end);
      this.mu.hook_add(this.uc.HOOK_MEM_WRITE, (...args) => {
        self.mmioWrite(addrNum(args[2]), Number(args[4]) >>> 0);
      }, 0, begin, end);
    }
  }

  hookUnmapped(address, type, args) {
    const addr = addrNum(address);
    const page = pageOf(addr);
    try {
      if ((addr >= 0x40000000 && addr < 0x60000000) || (addr >= 0xe0000000 && addr < 0xe0100000)) {
        this.map(page, 0x1000);
        return true;
      }
    } catch {
      return false;
    }
    if ((type === this.uc.MEM_FETCH_UNMAPPED || type === 21) && ((addr & 0xffffff00) >>> 0) === 0xffffff00) {
      this.pendingExcReturn = true;
      this.mu.emu_stop();
      return false;
    }
    this.stopReason = `unmapped 0x${addr.toString(16)} pc=0x${this.pc().toString(16)}`;
    this.mu.emu_stop();
    return false;
  }

  read32(addr) {
    const b = this.mu.mem_read(addr, 4);
    return u32(b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24));
  }

  write32(addr, value) {
    const v = u32(value);
    this.mu.mem_write(addr, Uint8Array.of(v & 255, (v >>> 8) & 255, (v >>> 16) & 255, (v >>> 24) & 255));
  }

  load(bytes) {
    const data = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
    if (data.length >= 4 && data[0] === 0x7f && data[1] === 0x45 && data[2] === 0x4c && data[3] === 0x46) {
      this.loadElf(data);
    } else {
      if (data.length < 8 || data.length > FLASH_SIZE) throw new Error("invalid firmware bin");
      this.mu.mem_write(FLASH_BASE, data);
    }
    this.resetCore();
    this.booted = false;
    this.stopReason = null;
  }

  loadElf(data) {
    const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
    const phoff = view.getUint32(28, true);
    const phentsize = view.getUint16(42, true);
    const phnum = view.getUint16(44, true);
    for (let i = 0; i < phnum; i++) {
      const off = phoff + i * phentsize;
      const pType = view.getUint32(off, true);
      const pOffset = view.getUint32(off + 4, true);
      const pVaddr = view.getUint32(off + 8, true);
      const pPaddr = view.getUint32(off + 12, true);
      const pFilesz = view.getUint32(off + 16, true);
      const pMemsz = view.getUint32(off + 20, true);
      if (pType !== 1 || pMemsz === 0) continue;
      if (pFilesz) {
        const payload = data.subarray(pOffset, pOffset + pFilesz);
        this.mu.mem_write(pVaddr, payload);
        if (pPaddr !== pVaddr) this.mu.mem_write(pPaddr, payload);
      }
      if (pMemsz > pFilesz) this.mu.mem_write(pVaddr + pFilesz, new Uint8Array(pMemsz - pFilesz));
    }
  }

  resetCore() {
    const sp = this.read32(FLASH_BASE);
    const reset = this.read32(FLASH_BASE + 4);
    this.mu.reg_write_i32(this.uc.ARM_REG_SP, sp);
    this.mu.reg_write_i32(this.uc.ARM_REG_PC, reset | 1);
    this.mu.reg_write_i32(this.uc.ARM_REG_XPSR, 0x01000000);
    this.mu.reg_write_i32(this.uc.ARM_REG_CONTROL, 0);
    this.mu.reg_write_i32(this.uc.ARM_REG_PRIMASK, 0);
    this.write32(SCB_VTOR, FLASH_BASE);
    this.write32(SCB_CPACR, 0x00f00000);
    this.mu.reg_write_i32(this.uc.ARM_REG_C1_C0_2, 0x00f00000);
  }

  usbBase(addr) {
    if (addr >= USB_HS_BASE && addr < USB_HS_BASE + 0x2000) return USB_HS_BASE;
    if (addr >= USB_FS_BASE && addr < USB_FS_BASE + 0x2000) return USB_FS_BASE;
    return 0;
  }

  pinLevel(port, pin) {
    if (port === PIN_SEED3[0] && pin === PIN_SEED3[1]) return 0;
    for (let i = 0; i < 4; i++) {
      if (PIN_BUTTONS[i][0] === port && PIN_BUTTONS[i][1] === pin) return this.buttons[i] ? 0 : 1;
    }
    for (let i = 0; i < 2; i++) {
      if (PIN_FEET[i][0] === port && PIN_FEET[i][1] === pin) return this.feet[i] ? 0 : 1;
    }
    const moder = this.read32(GPIO_BASE + port * 0x400);
    const mode = (moder >>> (pin * 2)) & 3;
    if (mode === 0) return 1;
    const odr = this.read32(GPIO_BASE + port * 0x400 + GPIO_ODR);
    return (odr >>> pin) & 1;
  }

  mmioRead(addr) {
    if (addr >= RCC_BASE && addr < RCC_BASE + 0x120) {
      let val = this.read32(addr);
      const off = addr - RCC_BASE;
      if (off === 0) {
        val = (val & 1) ? (val | 4) : (val & ~4);
        val = (val & 0x80) ? (val | 0x100) : (val & ~0x100);
        val = (val & 0x1000) ? (val | 0x2000) : (val & ~0x2000);
        val = (val & 0x10000) ? (val | 0x20000) : (val & ~0x20000);
        val = (val & 0x1000000) ? (val | 0x2000000) : (val & ~0x2000000);
        val = (val & 0x4000000) ? (val | 0x8000000) : (val & ~0x8000000);
        val = (val & 0x10000000) ? (val | 0x20000000) : (val & ~0x20000000);
      } else if (off === 0x10) {
        const sw = val & 7;
        val = (val & ~0x38) | (sw << 3);
      }
      return val >>> 0;
    }
    if (addr >= PWR_BASE && addr < PWR_BASE + 0x30) {
      let val = this.read32(addr);
      const off = addr - PWR_BASE;
      if (off === 0x04 || off === 0x18) val |= 1 << 13;
      return val >>> 0;
    }
    if (addr >= FLASH_R_BASE && addr < FLASH_R_BASE + 0x170) {
      let val = this.read32(addr);
      const off = addr - FLASH_R_BASE;
      if (off === 0x10 || off === 0x110) val &= ~7;
      return val >>> 0;
    }
    if (addr >= GPIO_BASE && addr < GPIO_BASE + 0x2c00) {
      const port = Math.floor((addr - GPIO_BASE) / 0x400);
      const off = (addr - GPIO_BASE) % 0x400;
      if (off !== GPIO_IDR) return this.read32((addr & 0xfffffffc) >>> 0);
      let idr = 0;
      for (let pin = 0; pin < 16; pin++) if (this.pinLevel(port, pin)) idr |= 1 << pin;
      return idr >>> 0;
    }
    if (addr === SPI1_BASE + SPI_SR || addr === SPI3_BASE + SPI_SR) return (1 << 1) | (1 << 3) | (1 << 4);
    if (addr === SAI1_BASE + 0x18 || addr === SAI1_BASE + 0x38) {
      return ((this.read32(addr) & ~0x00070000) | 0x00030000) >>> 0;
    }
    if (addr >= TIM2_BASE && addr < TIM2_BASE + 0x70) {
      if (addr === TIM2_BASE + 0x24) {
        this.tim2Cnt = (this.tim2Cnt + 1000) >>> 0;
        return this.tim2Cnt;
      }
      return this.read32(addr);
    }
    if (addr >= QSPI_BASE && addr < QSPI_BASE + 0x34) {
      const off = addr - QSPI_BASE;
      if (off === 0x08) return ((this.read32(addr) | 0x0e) & ~0x20) >>> 0;
      if (off === 0x20) return 0x02;
      return this.read32(addr);
    }
    if (addr >= FMC_BANK5_6 && addr < FMC_BANK5_6 + 0x20) return this.read32(addr) & ~0x20;
    if (addr >= ADC1_BASE && addr < ADC1_BASE + 0xd0) {
      const off = addr - ADC1_BASE;
      let val = this.read32(addr);
      if (off === 0) {
        val |= 1;
        val &= ~(1 << 8);
      } else if (off === 0x08) {
        val &= ~((1 << 31) | 1 | 2 | 4 | 8);
        val |= 1;
      }
      return val >>> 0;
    }
    const ubase = this.usbBase(addr);
    if (ubase) {
      const off = addr - ubase;
      let val = this.read32(addr);
      if (off === 0x10) {
        val |= 1 << 31;
        val &= ~((1 << 0) | (1 << 4) | (1 << 5));
      } else if (off === 0x14) val &= ~1;
      return val >>> 0;
    }
    if (addr >= RNG_BASE && addr < RNG_BASE + 0x10) {
      const off = addr - RNG_BASE;
      if (off === 0x04) return this.read32(addr) | 1;
      if (off === 0x08) return 0xa5a5a5a5;
      return this.read32(addr);
    }
    if (addr === SYSCFG_BASE + 0x20) return this.read32(addr) | (1 << 8);
    if (addr === SYST_CVR) return 0;
    if (addr >= NVIC_ISER && addr < NVIC_ISER + 0x20) return this.nvicIser[(addr - NVIC_ISER) >>> 2];
    return null;
  }

  mmioWrite(addr, value) {
    if ((addr >= SPI1_BASE + SPI_TXDR && addr < SPI1_BASE + SPI_TXDR + 4) ||
        (addr >= SPI3_BASE + SPI_TXDR && addr < SPI3_BASE + SPI_TXDR + 4)) {
      if (addr >= SPI1_BASE && addr < SPI1_BASE + 0x400) this.spi1Bytes++;
      else this.spi3Bytes++;
    }
    if (addr >= GPIO_BASE && addr < GPIO_BASE + 0x2c00) {
      const port = Math.floor((addr - GPIO_BASE) / 0x400);
      const off = (addr - GPIO_BASE) % 0x400;
      if (off === GPIO_BSRR) {
        const odrAddr = GPIO_BASE + port * 0x400 + GPIO_ODR;
        let odr = this.read32(odrAddr);
        odr |= value & 0xffff;
        odr &= ~((value >>> 16) & 0xffff);
        this.write32(odrAddr, odr);
      }
    }
    const ubase = this.usbBase(addr);
    if (ubase && addr - ubase === 0x10) {
      let stored = this.read32(ubase + 0x10);
      stored &= ~((1 << 0) | (1 << 4) | (1 << 5));
      stored |= 1 << 31;
      this.write32(ubase + 0x10, stored);
    }
    if (addr >= NVIC_ISER && addr < NVIC_ISER + 0x20) {
      const idx = (addr - NVIC_ISER) >>> 2;
      this.nvicIser[idx] |= value;
      this.write32(NVIC_ISER + idx * 4, this.nvicIser[idx]);
    } else if (addr >= NVIC_ICER && addr < NVIC_ICER + 0x20) {
      const idx = (addr - NVIC_ICER) >>> 2;
      this.nvicIser[idx] &= ~value;
      this.write32(NVIC_ISER + idx * 4, this.nvicIser[idx]);
    }
    if (addr === DMA1_BASE + 8 || addr === DMA1_BASE + 12) {
      const status = addr < DMA1_BASE + 12 ? DMA1_BASE : DMA1_BASE + 4;
      this.write32(status, this.read32(status) & ~value);
    }
    if (addr === SPI1_BASE + SPI_IFCR || addr === SPI3_BASE + SPI_IFCR) {
      const sr = addr - SPI_IFCR + SPI_SR;
      this.write32(sr, this.read32(sr) & ~value);
    }
  }

  irqEnabled(irq) {
    if (irq < 16) return true;
    const ext = irq - 16;
    return (this.nvicIser[ext >>> 5] & (1 << (ext & 31))) !== 0;
  }

  enterException(irq) {
    if (this.inException) return false;
    if (this.mu.reg_read_i32(this.uc.ARM_REG_PRIMASK) & 1) return false;
    if (irq >= 16 && !this.irqEnabled(irq)) return false;
    let vtor = this.read32(SCB_VTOR) || FLASH_BASE;
    const handler = this.read32(vtor + irq * 4);
    if (!handler) return false;
    let sp = this.mu.reg_read_i32(this.uc.ARM_REG_SP) >>> 0;
    const xpsr = this.mu.reg_read_i32(this.uc.ARM_REG_XPSR) >>> 0;
    const pc = this.mu.reg_read_i32(this.uc.ARM_REG_PC) >>> 0;
    const frame = [
      this.mu.reg_read_i32(this.uc.ARM_REG_R0) >>> 0,
      this.mu.reg_read_i32(this.uc.ARM_REG_R1) >>> 0,
      this.mu.reg_read_i32(this.uc.ARM_REG_R2) >>> 0,
      this.mu.reg_read_i32(this.uc.ARM_REG_R3) >>> 0,
      this.mu.reg_read_i32(this.uc.ARM_REG_R12) >>> 0,
      this.mu.reg_read_i32(this.uc.ARM_REG_LR) >>> 0,
      (pc & ~1) >>> 0,
      xpsr,
    ];
    const sregs = [];
    for (let i = 0; i < 16; i++) sregs.push(this.readS(i));
    const fpscr = this.mu.reg_read_i32(this.uc.ARM_REG_FPSCR) >>> 0;
    if (sp & 4) {
      sp -= 4;
      frame[7] |= 1 << 9;
    }
    // Cortex-M7 stacks S0-S15 and FPSCR above the integer frame.
    sp -= 0x48;
    for (let i = 0; i < 16; i++) this.write32(sp + i * 4, sregs[i]);
    this.write32(sp + 0x40, fpscr);
    this.write32(sp + 0x44, 0);
    sp -= 32;
    for (let i = 0; i < 8; i++) this.write32(sp + i * 4, frame[i]);
    this.mu.reg_write_i32(this.uc.ARM_REG_SP, sp);
    this.mu.reg_write_i32(this.uc.ARM_REG_LR, 0xffffffe9);
    this.mu.reg_write_i32(this.uc.ARM_REG_PC, handler | 1);
    this.mu.reg_write_i32(this.uc.ARM_REG_XPSR, (xpsr & 0xff000000) | irq);
    this.mu.reg_write_i32(this.uc.ARM_REG_FPSCR, 0);
    this.inException = true;
    return true;
  }

  leaveException() {
    let sp = this.mu.reg_read_i32(this.uc.ARM_REG_SP) >>> 0;
    const words = [];
    for (let i = 0; i < 8; i++) words.push(this.read32(sp + i * 4));
    sp += 32;
    for (let i = 0; i < 16; i++) this.writeS(i, this.read32(sp + i * 4));
    this.mu.reg_write_i32(this.uc.ARM_REG_FPSCR, this.read32(sp + 0x40));
    sp += 0x48;
    if (words[7] & (1 << 9)) sp += 4;
    this.mu.reg_write_i32(this.uc.ARM_REG_R0, words[0]);
    this.mu.reg_write_i32(this.uc.ARM_REG_R1, words[1]);
    this.mu.reg_write_i32(this.uc.ARM_REG_R2, words[2]);
    this.mu.reg_write_i32(this.uc.ARM_REG_R3, words[3]);
    this.mu.reg_write_i32(this.uc.ARM_REG_R12, words[4]);
    this.mu.reg_write_i32(this.uc.ARM_REG_LR, words[5]);
    this.mu.reg_write_i32(this.uc.ARM_REG_PC, words[6] | 1);
    this.mu.reg_write_i32(this.uc.ARM_REG_XPSR, words[7] | 0x01000000);
    this.mu.reg_write_i32(this.uc.ARM_REG_SP, sp);
    this.inException = false;
    this.pendingExcReturn = false;
  }

  readS(index) {
    const d = this.mu.reg_read_i64(this.uc.ARM_REG_D0 + (index >> 1));
    const bits = typeof d === "bigint" ? d : BigInt(d);
    return Number((index & 1) ? (bits >> 32n) & 0xffffffffn : bits & 0xffffffffn) >>> 0;
  }

  writeS(index, value) {
    const reg = this.uc.ARM_REG_D0 + (index >> 1);
    const d = this.mu.reg_read_i64(reg);
    let bits = typeof d === "bigint" ? d : BigInt(d);
    const word = BigInt(value >>> 0);
    bits = (index & 1) ? ((bits & 0xffffffffn) | (word << 32n)) : ((bits & 0xffffffff00000000n) | word);
    this.mu.reg_write_i64(reg, bits);
  }

  pc() {
    return ((this.mu.reg_read_i32(this.uc.ARM_REG_PC) >>> 0) & ~1) >>> 0;
  }

  excReturnPending() {
    return this.pendingExcReturn || ((((this.mu.reg_read_i32(this.uc.ARM_REG_PC) >>> 0) & 0xffffff00) >>> 0) === 0xffffff00);
  }

  insnLength(pc) {
    const b = this.mu.mem_read(pc, 2);
    const half = b[0] | (b[1] << 8);
    const top = half & 0xf800;
    return top === 0xe800 || top === 0xf000 || top === 0xf800 ? 4 : 2;
  }

  emulateVfp() {
    const pc = this.pc();
    const length = this.insnLength(pc);
    for (const name of CORE_REGS) {
      this.helper.reg_write_i32(this.uc[`ARM_REG_${name}`], this.mu.reg_read_i32(this.uc[`ARM_REG_${name}`]));
    }
    for (let i = 0; i < 16; i++) {
      this.helper.reg_write_i64(this.uc.ARM_REG_D0 + i, this.mu.reg_read_i64(this.uc.ARM_REG_D0 + i));
    }
    this.helper.reg_write_i32(this.uc.ARM_REG_C1_C0_2, 0x00f00000);
    this.syncHelperMemory();
    this.vfpCount++;
    try {
      this.helper.emu_start((pc | 1) >>> 0, pc + length, 0, 1);
    } catch {
      return false;
    }
    this.syncMainMemoryFromHelper();
    for (const name of CORE_REGS) {
      this.mu.reg_write_i32(this.uc[`ARM_REG_${name}`], this.helper.reg_read_i32(this.uc[`ARM_REG_${name}`]));
    }
    for (let i = 0; i < 16; i++) {
      this.mu.reg_write_i64(this.uc.ARM_REG_D0 + i, this.helper.reg_read_i64(this.uc.ARM_REG_D0 + i));
    }
    return true;
  }

  reg(name) {
    return this.mu.reg_read_i32(this.uc[`ARM_REG_${name}`]) >>> 0;
  }

  setReg(name, value) {
    this.mu.reg_write_i32(this.uc[`ARM_REG_${name}`], value >>> 0);
  }

  condPassed(cond) {
    const x = this.reg("XPSR");
    const n = (x >>> 31) & 1;
    const z = (x >>> 30) & 1;
    const c = (x >>> 29) & 1;
    const v = (x >>> 28) & 1;
    switch (cond) {
      case 0: return z === 1;
      case 1: return z === 0;
      case 2: return c === 1;
      case 3: return c === 0;
      case 4: return n === 1;
      case 5: return n === 0;
      case 6: return v === 1;
      case 7: return v === 0;
      case 8: return c === 1 && z === 0;
      case 9: return c === 0 || z === 1;
      case 10: return n === v;
      case 11: return n !== v;
      case 12: return z === 0 && n === v;
      case 13: return z === 1 || n !== v;
      default: return true;
    }
  }

  signExtend(value, bits) {
    const shift = 32 - bits;
    return (value << shift) >> shift;
  }

  isBranch(pc) {
    const b = this.mu.mem_read(pc, 4);
    const hw = b[0] | (b[1] << 8);
    const hw2 = b[2] | (b[3] << 8);
    if ((hw & 0xf800) === 0xe000) return true;
    if ((hw & 0xf000) === 0xd000 && (hw & 0x0f00) !== 0x0f00) return true;
    if ((hw & 0xff00) === 0x4700) return true;
    if ((hw & 0xf500) === 0xb100) return true;
    if ((hw & 0xff00) === 0xbd00) return true;
    if ((hw & 0xfff0) === 0xf850 && ((hw2 >> 12) & 0xf) === 0xf) return true;
    if ((hw & 0xf800) === 0xf000 && ((hw2 & 0xd000) === 0x9000 || (hw2 & 0xd000) === 0xd000 || (hw2 & 0xd000) === 0xc000)) return true;
    return false;
  }

  executeBranch(pc) {
    const b = this.mu.mem_read(pc, 4);
    const hw = b[0] | (b[1] << 8);
    const hw2 = b[2] | (b[3] << 8);
    const gpr = ["R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "R9", "R10", "R11", "R12", "SP", "LR", "PC"];
    if ((hw & 0xf800) === 0xe000) {
      const imm = this.signExtend(hw & 0x7ff, 11) << 1;
      this.setReg("PC", (pc + 4 + imm) | 1);
      return;
    }
    if ((hw & 0xf000) === 0xd000 && (hw & 0x0f00) !== 0x0f00) {
      const cond = (hw >> 8) & 0xf;
      if (this.condPassed(cond)) {
        const imm = this.signExtend(hw & 0xff, 8) << 1;
        this.setReg("PC", (pc + 4 + imm) | 1);
      } else {
        this.setReg("PC", (pc + 2) | 1);
      }
      return;
    }
    if ((hw & 0xff87) === 0x4700 || (hw & 0xff87) === 0x4780) {
      const rm = (hw >> 3) & 0xf;
      const target = rm === 15 ? pc + 4 : this.reg(gpr[rm]);
      if ((hw & 0xff87) === 0x4780) this.setReg("LR", (pc + 2) | 1);
      this.setReg("PC", target | 1);
      return;
    }
    if ((hw & 0xf500) === 0xb100) {
      const rn = hw & 7;
      const imm = (((hw >> 9) & 1) << 6) | (((hw >> 3) & 0x1f) << 1);
      const nonzero = this.reg(gpr[rn]) !== 0;
      const cbnz = (hw & 0x0800) !== 0;
      this.setReg("PC", ((cbnz ? nonzero : !nonzero) ? pc + 4 + imm : pc + 2) | 1);
      return;
    }
    if ((hw & 0xfff0) === 0xf850 && ((hw2 >> 12) & 0xf) === 0xf) {
      const rn = hw & 0xf;
      const imm8 = hw2 & 0xff;
      const p = (hw2 >> 10) & 1;
      const u = (hw2 >> 9) & 1;
      const w = (hw2 >> 8) & 1;
      let base = rn === 15 ? pc + 4 : this.reg(gpr[rn]);
      const offset = u ? imm8 : -imm8;
      const addr = p ? (base + offset) >>> 0 : base;
      const target = this.read32(addr);
      if (w || !p) this.setReg(gpr[rn], (base + offset) >>> 0);
      this.setReg("PC", target | 1);
      return;
    }
    if ((hw & 0xfe00) === 0xbc00 || (hw & 0xfe00) === 0xbd00) {
      let sp = this.reg("SP");
      const list = hw & 0xff;
      for (let i = 0; i < 8; i++) {
        if (list & (1 << i)) {
          this.setReg(gpr[i], this.read32(sp));
          sp += 4;
        }
      }
      if (hw & 0x100) {
        const target = this.read32(sp);
        sp += 4;
        this.setReg("SP", sp);
        this.setReg("PC", target | 1);
      } else {
        this.setReg("SP", sp);
        this.setReg("PC", (pc + 2) | 1);
      }
      return;
    }
    if ((hw & 0xf800) === 0xf000) {
      const s = (hw >> 10) & 1;
      const imm10 = hw & 0x3ff;
      const j1 = (hw2 >> 13) & 1;
      const j2 = (hw2 >> 11) & 1;
      const i1 = (~(j1 ^ s)) & 1;
      const i2 = (~(j2 ^ s)) & 1;
      const imm11 = hw2 & 0x7ff;
      const imm = this.signExtend((s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1), 25);
      if ((hw2 & 0xd000) === 0xd000 || (hw2 & 0xd000) === 0xc000) this.setReg("LR", (pc + 4) | 1);
      let target = pc + 4 + imm;
      if ((hw2 & 0xd000) === 0xc000) target = (target & ~3) >>> 0;
      this.setReg("PC", target | 1);
      return;
    }
    throw new Error(`unhandled branch at 0x${pc.toString(16)}`);
  }

  emuUntil(count) {
    // unicorn.js TCI translates past the current instruction and can WASM-trap
    // on a later opcode. Step sequential instructions with an until address and
    // execute branches in JS so the target block is not translated early.
    let remaining = count;
    while (remaining > 0) {
      if (this.excReturnPending()) this.leaveException();
      const pc = this.pc();
      const len = this.insnLength(pc);
      const start = (pc | 1) >>> 0;
      try {
        if (this.isBranch(pc)) this.executeBranch(pc);
        else this.mu.emu_start(start, (pc + len) >>> 0, 0, 0);
        remaining--;
      } catch (err) {
        if (this.excReturnPending()) {
          this.pendingExcReturn = true;
          remaining = Math.max(remaining - 1, 0);
          continue;
        }
        if (this.emulateVfp()) {
          remaining = Math.max(remaining - 1, 0);
          continue;
        }
        this.stopReason = `${err} pc=0x${this.pc().toString(16)}`;
        throw err;
      }
    }
  }

  // Where a DMA1 stream reads or writes memory. 0 until it is started.
  dmaMemory(stream) {
    return this.read32(DMA1_BASE + 0x1c + stream * 0x18) >>> 0;
  }

  // Streams 0 and 1 carry audio. Which one goes to the codec depends on the Seed.
  audioBuffer(toCodec) {
    const dir = (this.read32(DMA1_BASE + 0x10) >>> 6) & 3;
    return this.dmaMemory((dir === 1) === toCodec ? 0 : 1);
  }

  fillAdc() {
    const buffer = this.dmaMemory(2);
    if (!buffer) return;
    const buf = new Uint8Array(8);
    for (let i = 0; i < 4; i++) {
      const k = Math.max(0, Math.min(1, this.knobs[i]));
      const s = (k * 65535) & 0xffff;
      buf[i * 2] = s & 255;
      buf[i * 2 + 1] = s >>> 8;
    }
    this.mu.mem_write(buffer, buf);
  }

  dmaEnabled(stream) {
    return (this.read32(DMA1_BASE + 0x10 + stream * 0x18) & 1) !== 0;
  }

  fillAudioRx(offset, words) {
    const payload = new Uint8Array(words * 4);
    const view = new DataView(payload.buffer);
    if (this.hostIn) {
      for (let i = 0; i < words; i++) {
        let x = this.hostIn[i] || 0;
        if (x > 1) x = 1;
        if (x < -1) x = -1;
        view.setInt32(i * 4, (x * 8388607) & 0xffffff, true);
      }
    } else {
      const t = this.audioCallbacks;
      for (let i = 0; i < words; i++) {
        const sample = Math.trunc(0.2 * 8388607 * Math.sin(2 * Math.PI * (t * words + i) / 48));
        view.setInt32(i * 4, sample & 0xffffff, true);
      }
    }
    this.mu.mem_write(this.audioBuffer(false) + offset * 4, payload);
  }

  captureAudioTx(offset, words) {
    const raw = this.mu.mem_read(this.audioBuffer(true) + offset * 4, words * 4);
    const view = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
    for (let i = 0; i < words; i++) this.hostOut[i] = view.getInt32(i * 4, true) / 8388607;
  }

  serviceAudio() {
    if (!this.dmaEnabled(1)) return;
    const half = this.audioPhase & 1;
    const words = 96;
    const offset = half ? words : 0;
    this.fillAudioRx(offset, words);
    let lisr = this.read32(DMA1_BASE);
    if (half === 0) lisr |= (1 << 10) | (1 << 4);
    else lisr |= (1 << 11) | (1 << 5);
    this.write32(DMA1_BASE, lisr);
    if (this.enterException(16 + 12)) {
      this.audioPhase++;
      this.audioCallbacks++;
      this.pendingAudio = [offset, words];
    }
  }

  serviceIrqs() {
    if (this.inException) return;
    this.fillAdc();
    if ((this.read32(SYST_CSR) & 3) === 3 && this.enterException(15)) return;
    this.serviceAudio();
  }

  runSlice(count = 80000) {
    this.emuUntil(count);
    if (this.excReturnPending()) this.leaveException();
    this.tim2Cnt = (this.tim2Cnt + 2000) >>> 0;
    this.write32(TIM2_BASE + 0x24, this.tim2Cnt);
    this.serviceIrqs();
    if (this.inException) {
      this.emuUntil(count);
      if (this.excReturnPending()) this.leaveException();
    }
    if (this.pendingAudio && !this.inException) {
      this.captureAudioTx(this.pendingAudio[0], this.pendingAudio[1]);
      this.pendingAudio = null;
    }
    if (!this.inException) {
      this.serviceAudio();
      if (this.inException) {
        this.emuUntil(count);
        if (this.excReturnPending()) this.leaveException();
      }
      if (this.pendingAudio && !this.inException) {
        this.captureAudioTx(this.pendingAudio[0], this.pendingAudio[1]);
        this.pendingAudio = null;
      }
    }
  }

  fbNonzero() {
    const fb = this.mu.mem_read(FB_ADDR, TFT_W * TFT_H * 2);
    let n = 0;
    for (let i = 0; i < fb.length; i += 2) if (fb[i] | fb[i + 1]) n++;
    return n;
  }

  framebuffer() {
    return this.mu.mem_read(FB_ADDR, TFT_W * TFT_H * 2);
  }

  boot() {
    for (let i = 0; i < 4000; i++) {
      this.runSlice(80000);
      if (this.audioCallbacks >= 8 && this.spi1Bytes > 200000 && this.fbNonzero() > 1000) {
        this.booted = true;
        return;
      }
    }
    if ((this.spi1Bytes > 0 && (this.spi3Bytes > 0 || (this.read32(TIM3_BASE) & 1))) || this.audioCallbacks > 0 || this.fbNonzero() > 100) {
      this.booted = true;
      return;
    }
    throw new Error(this.stopReason || "boot timed out");
  }

  runAudioBlock(inLr, outLr) {
    if (!this.booted) this.boot();
    this.hostIn = inLr;
    const start = this.audioCallbacks;
    for (let i = 0; i < 64; i++) {
      this.runSlice(12000);
      if (this.audioCallbacks > start) {
        outLr.set(this.hostOut);
        return;
      }
    }
    throw new Error(this.stopReason || "audio block timed out");
  }

  effectIndex() {
    return this.read32(EFFECT_INDEX_ADDR) & 0xff;
  }
}
