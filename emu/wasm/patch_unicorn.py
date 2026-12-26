#!/usr/bin/env python3
"""Patch the Unicorn TCI tree so WASM can call every ARM helper.

WebAssembly rejects indirect calls whose signature does not match the
callee. TCI therefore routes every helper through a uniform adapter, and
looks up that adapter in the current engine's helper table.
"""

from pathlib import Path
import shutil
import sys


def replace_once(path: Path, old: str, new: str) -> None:
    text = path.read_text()
    if new in text:
        return
    if old not in text:
        raise SystemExit(f"{path}: expected text not found:\n{old}")
    path.write_text(text.replace(old, new, 1))


def main() -> None:
    src = Path(sys.argv[1])
    adapter_src = Path(__file__).with_name("helper-adapter.h")
    shutil.copy2(adapter_src, src / "qemu/include/exec/helper-adapter.h")

    replace_once(
        src / "qemu/target/arm/translate.c",
        "/*\n *  ARM translation\n",
        "/* Define TCI/WASM helper adapters in this translation unit. */\n"
        "#define GEN_ADAPTER_DEFINE\n"
        "/*\n *  ARM translation\n",
    )

    for header, needle in (
        ("qemu/include/exec/helper-gen.h", '#include "exec/helper-head.h"\n'),
        ("qemu/include/exec/helper-proto.h", '#include "exec/helper-head.h"\n'),
        ("qemu/include/exec/helper-tcg.h", '#include "exec/helper-head.h"\n'),
    ):
        replace_once(
            src / header,
            needle,
            needle + '#include "exec/helper-adapter.h"\n',
        )

    gen = src / "qemu/include/exec/helper-gen.h"
    text = gen.read_text()
    if "adapter_helper_" not in text:
        text = text.replace(
            "#define DEF_HELPER_FLAGS_0(name, flags, ret)",
            "#define DEF_HELPER_FLAGS_0(name, flags, ret)                            \\\n"
            "GEN_ADAPTER_0(name, ret)",
        )
        for n, decl in (
            (1, "GEN_ADAPTER_1(name, ret, t1)"),
            (2, "GEN_ADAPTER_2(name, ret, t1, t2)"),
            (3, "GEN_ADAPTER_3(name, ret, t1, t2, t3)"),
            (4, "GEN_ADAPTER_4(name, ret, t1, t2, t3, t4)"),
            (5, "GEN_ADAPTER_5(name, ret, t1, t2, t3, t4, t5)"),
            (6, "GEN_ADAPTER_6(name, ret, t1, t2, t3, t4, t5, t6)"),
        ):
            args = ", ".join(["name", "flags", "ret"] + [f"t{i}" for i in range(1, n + 1)])
            text = text.replace(
                f"#define DEF_HELPER_FLAGS_{n}({args})",
                f"#define DEF_HELPER_FLAGS_{n}({args})"
                + " " * max(1, 40 - len(args))
                + "\\\n"
                + decl,
            )
        text = text.replace("HELPER(name)", "glue(adapter_helper_, name)")
        gen.write_text(text)

    proto = src / "qemu/include/exec/helper-proto.h"
    text = proto.read_text()
    if "GEN_ADAPTER_DECLARE" not in text:
        for n in range(0, 7):
            if n == 0:
                old = "#define DEF_HELPER_FLAGS_0(name, flags, ret) \\\n"
            else:
                args = ", ".join(["name", "flags", "ret"] + [f"t{i}" for i in range(1, n + 1)])
                old = f"#define DEF_HELPER_FLAGS_{n}({args}) \\\n"
            text = text.replace(old, old + "GEN_ADAPTER_DECLARE(name) \\\n", 1)
        proto.write_text(text)

    tcg_h = src / "qemu/include/exec/helper-tcg.h"
    text = tcg_h.read_text()
    if "adapter_helper_" not in text:
        tcg_h.write_text(text.replace(".func = HELPER(NAME)", ".func = glue(adapter_helper_, NAME)"))

    op = src / "qemu/include/tcg/tcg-op.h"
    replace_once(
        op,
        "if (puc->hooks_count[hook_type] == 1 && !(type & UC_HOOK_FLAG_NO_STOP))",
        "if (0 && puc->hooks_count[hook_type] == 1 && !(type & UC_HOOK_FLAG_NO_STOP))",
    )

    tcg = src / "qemu/tcg/tcg.c"
    text = tcg.read_text()
    if "always pair-split args for TCI adapter ABI" not in text:
        old = """#endif /* TCG_TARGET_EXTEND_ARGS */

    op = tcg_emit_op(tcg_ctx, INDEX_op_call);
"""
        new = """#endif /* TCG_TARGET_EXTEND_ARGS */

#if TCG_TARGET_REG_BITS == 32
    /* Every logical helper argument occupies a (lo, hi) pair so the
     * WASM adapters can reconstruct it. Narrow args are zero-extended. */
    for (i = 0; i < nargs; i++) {
        int arg_is_64bit = sizemask & (1 << (i + 1) * 2);
        if (!arg_is_64bit) {
            TCGv_i64 ext_temp = tcg_temp_new_i64(tcg_ctx);
            TCGv_i64 ext_orig = temp_tcgv_i64(tcg_ctx, args[i]);
            tcg_gen_ext32u_i64(tcg_ctx, ext_temp, ext_orig);
            args[i] = tcgv_i64_temp(tcg_ctx, ext_temp);
        }
    }
#endif

    op = tcg_emit_op(tcg_ctx, INDEX_op_call);
"""
        if old not in text:
            raise SystemExit("tcg.c: call emit site not found")
        text = text.replace(old, new, 1)
        text = text.replace(
            "        int is_64bit = sizemask & (1 << (i+1)*2);\n"
            "        if (TCG_TARGET_REG_BITS < 64 && is_64bit) {",
            "        int is_64bit = sizemask & (1 << (i+1)*2);\n"
            "#if TCG_TARGET_REG_BITS == 32\n"
            "        is_64bit = 1; /* always pair-split args for TCI adapter ABI */\n"
            "#endif\n"
            "        if (TCG_TARGET_REG_BITS < 64 && is_64bit) {",
            1,
        )
        tcg.write_text(text)

    tci = src / "qemu/tcg/tci.c"
    replace_once(tci, '#include "tcg/tcg-op.h"\n', '#include "tcg/tcg-op.h"\n#include "cpu.h"\n#include "uc_priv.h"\n')

    ffi = src / "qemu/tcg/ffi.inc.c"
    ffi.write_text(
        """extern GHashTable *global_helper_table;
typedef struct TCGHelperInfo {
    void *func;
    const char *name;
    unsigned flags;
    unsigned sizemask;
    unsigned n_args;
} TCGHelperInfo;

/* TCI call arguments skip R4. See tcg_target_call_iarg_regs. */
static const TCGReg tci_call_regs[12] = {
    TCG_REG_R0, TCG_REG_R1, TCG_REG_R2, TCG_REG_R3,
    TCG_REG_R5, TCG_REG_R6, TCG_REG_R7, TCG_REG_R8,
    TCG_REG_R9, TCG_REG_R10, TCG_REG_R11, TCG_REG_R12
};

static uint64_t do_op_call(tcg_target_ulong *regs, tcg_target_ulong t0) {
    TCGHelperInfo *info;
    CPUARMState *env = (CPUARMState *)(uintptr_t)regs[TCG_AREG0];
    GHashTable *helper_table = global_helper_table;

    if (env && env->uc && env->uc->tcg_ctx && env->uc->tcg_ctx->helper_table)
        helper_table = env->uc->tcg_ctx->helper_table;

    info = g_hash_table_lookup(helper_table, (gpointer)t0);
    if (info == NULL) {
        fprintf(stderr, "tci.c: g_hash_table_lookup\\n");
        abort();
    }

#if TCG_TARGET_REG_BITS == 32
    /* Every helper is an adapter: uint64_t(12 x uint32_t). */
    return ((uint64_t (*)(uint32_t, uint32_t, uint32_t, uint32_t,
                          uint32_t, uint32_t, uint32_t, uint32_t,
                          uint32_t, uint32_t, uint32_t, uint32_t))t0)(
        tci_read_reg(regs, tci_call_regs[0]),
        tci_read_reg(regs, tci_call_regs[1]),
        tci_read_reg(regs, tci_call_regs[2]),
        tci_read_reg(regs, tci_call_regs[3]),
        tci_read_reg(regs, tci_call_regs[4]),
        tci_read_reg(regs, tci_call_regs[5]),
        tci_read_reg(regs, tci_call_regs[6]),
        tci_read_reg(regs, tci_call_regs[7]),
        tci_read_reg(regs, tci_call_regs[8]),
        tci_read_reg(regs, tci_call_regs[9]),
        tci_read_reg(regs, tci_call_regs[10]),
        tci_read_reg(regs, tci_call_regs[11]));
#else
    (void)info;
    abort();
#endif
}
"""
    )


if __name__ == "__main__":
    main()
