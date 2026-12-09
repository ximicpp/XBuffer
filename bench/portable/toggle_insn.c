/* qemu TCG plugin: counts guest instructions executed between toggles.
 * Every execution of the instruction at mark=0xADDR (the first instruction of
 * the bench's bench_mark()) switches counting on or off, like callgrind's
 * CALLGRIND_TOGGLE_COLLECT. Prints "collected N total M" at exit.
 * Single-threaded guests only. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

static uint64_t counter;    /* every instruction, added per TB at TB entry */
static uint64_t start;
static uint64_t collected;
static uint64_t toggles;
static int on;
static uint64_t mark_addr;

static void mark_cb(unsigned int vcpu, void *udata)
{
    (void)vcpu;
    (void)udata;
    if (on) collected += counter - start;
    else start = counter;
    on = !on;
    ++toggles;
}

static void tb_trans(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    (void)id;
    size_t n = qemu_plugin_tb_n_insns(tb);
    qemu_plugin_register_vcpu_tb_exec_inline(tb, QEMU_PLUGIN_INLINE_ADD_U64, &counter, n);
    for (size_t i = 0; i < n; ++i) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        if (qemu_plugin_insn_vaddr(insn) == mark_addr)
            qemu_plugin_register_vcpu_insn_exec_cb(insn, mark_cb, QEMU_PLUGIN_CB_NO_REGS, NULL);
    }
}

static void at_exit(qemu_plugin_id_t id, void *p)
{
    (void)id;
    (void)p;
    char buf[160];
    snprintf(buf, sizeof buf, "collected %" PRIu64 " total %" PRIu64 " toggles %" PRIu64 "\n",
             collected, counter, toggles);
    qemu_plugin_outs(buf);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    (void)info;
    for (int i = 0; i < argc; ++i)
        if (strncmp(argv[i], "mark=", 5) == 0) mark_addr = strtoull(argv[i] + 5, NULL, 0);
    if (!mark_addr) {
        fprintf(stderr, "toggle_insn: mark=0xADDR is required\n");
        return -1;
    }
    qemu_plugin_register_vcpu_tb_trans_cb(id, tb_trans);
    qemu_plugin_register_atexit_cb(id, at_exit, NULL);
    return 0;
}
