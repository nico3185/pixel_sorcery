/* gba_ref - the Game Boy Advance reference player and tracer (mGBA 0.10.5's core, its HLE BIOS, headless).
 *
 *   gba_ref <rom.gba> [frames]
 *
 * Runs the cartridge for `frames` frames (default 600), one instruction at a time, recording every instruction
 * address that executes and the mode it executes in (ARM or Thumb) - ROM, IWRAM, EWRAM and the BIOS alike (the
 * games copy hot code to IWRAM: its addresses are seeds too).
 *   GBA_PCS=file          the executed-code map: "ADDR MODE COUNT" per instruction address (hex address, A/T, count)
 *   GBA_PRESS=F:KEYS:LEN[,...]  hold KEYS (hex GBA key mask: A 1, B 2, Select 4, Start 8, Right 10, Left 20, Up 40,
 *                         Down 80, R 100, L 200) from frame F for LEN frames - enough to pass a title screen
 *   GBA_SHOT=file         the last frame as a PPM picture (240x160)
 * No BIOS image is used: mGBA's built-in HLE BIOS answers the system calls (SWI).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <mgba/core/core.h>
#include <mgba/gba/core.h>
#include <mgba/internal/arm/arm.h>
#include <mgba-util/vfs.h>
#include <mgba/core/log.h>
#include <stdarg.h>

static void quiet(struct mLogger *l, int category, enum mLogLevel level, const char *fmt, va_list args) {
    (void)l; (void)category; (void)fmt; (void)args;
    if (level & (mLOG_FATAL | mLOG_ERROR)) { vfprintf(stderr, fmt, args); fputc('\n', stderr); }   /* only real errors */
}
static struct mLogger s_log = { .log = quiet };

/* executed-code counters by region: BIOS 16 KB, EWRAM 256 KB, IWRAM 32 KB, ROM 32 MB; a halfword granule (Thumb) */
struct region { uint32_t base, size; uint32_t *arm, *thumb; };
static struct region R[] = {
    { 0x00000000, 0x4000 }, { 0x02000000, 0x40000 }, { 0x03000000, 0x8000 }, { 0x08000000, 0x2000000 },
};
#define NR (int)(sizeof R / sizeof R[0])

static void hit(uint32_t pc, int thumb) {
    for (int i = 0; i < NR; i++)
        if (pc - R[i].base < R[i].size) {
            uint32_t **m = thumb ? &R[i].thumb : &R[i].arm;
            if (!*m) *m = calloc(R[i].size / 2, sizeof(uint32_t));
            (*m)[(pc - R[i].base) >> 1]++;
            return;
        }
}

struct press { unsigned f, keys, len; };

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: gba_ref <rom.gba> [frames]\n"); return 1; }
    unsigned frames = argc > 2 ? (unsigned)atoi(argv[2]) : 600;
    struct press P[64]; int np = 0;
    const char *e = getenv("GBA_PRESS");
    for (const char *s = e; s && *s && np < 64; ) {
        if (sscanf(s, "%u:%x:%u", &P[np].f, &P[np].keys, &P[np].len) == 3) np++;
        s = strchr(s, ','); if (s) s++;
    }
    mLogSetDefaultLogger(&s_log);              /* mGBA logs every DMA and BIOS call by default */
    struct mCore *core = GBACoreCreate();
    if (!core || !core->init(core)) { fprintf(stderr, "gba_ref: no core\n"); return 1; }
    mCoreInitConfig(core, NULL);
    static color_t video[240 * 160];
    core->setVideoBuffer(core, video, 240);
    struct VFile *vf = VFileOpen(argv[1], O_RDONLY);
    if (!vf || !core->loadROM(core, vf)) { fprintf(stderr, "gba_ref: cannot load %s\n", argv[1]); return 1; }
    core->reset(core);
    struct ARMCore *cpu = core->cpu;
    unsigned long long n = 0;
    while (core->frameCounter(core) < frames) {
        unsigned fr = core->frameCounter(core), keys = 0;
        for (int i = 0; i < np; i++) if (fr >= P[i].f && fr < P[i].f + P[i].len) keys |= P[i].keys;
        core->setKeys(core, keys);
        while (cpu->cycles >= cpu->nextEvent) cpu->irqh.processEvents(cpu);   /* as ARMRun: an IRQ may move the PC */
        int thumb = cpu->executionMode == MODE_THUMB;
        hit((uint32_t)cpu->gprs[ARM_PC] - (thumb ? WORD_SIZE_THUMB : WORD_SIZE_ARM), thumb);
        core->step(core);
        n++;
    }
    fprintf(stderr, "gba_ref: %u frames, %llu instructions\n", frames, n);
    const char *pcs = getenv("GBA_PCS");
    if (pcs) {
        FILE *f = fopen(pcs, "w"); unsigned long long distinct = 0;
        for (int i = 0; f && i < NR; i++)
            for (uint32_t k = 0; k < R[i].size / 2; k++) {
                if (R[i].arm && R[i].arm[k]) { fprintf(f, "%08X A %u\n", R[i].base + k * 2, R[i].arm[k]); distinct++; }
                if (R[i].thumb && R[i].thumb[k]) { fprintf(f, "%08X T %u\n", R[i].base + k * 2, R[i].thumb[k]); distinct++; }
            }
        if (f) fclose(f);
        fprintf(stderr, "gba_ref: %llu distinct instruction addresses -> %s\n", distinct, pcs);
    }
    const char *shot = getenv("GBA_SHOT");
    if (shot) {
        FILE *f = fopen(shot, "wb");
        if (f) {
            fprintf(f, "P6\n240 160\n255\n");
            for (int i = 0; i < 240 * 160; i++) {   /* color_t: 32-bit XBGR8 */
                uint32_t c = video[i]; unsigned char px[3] = { c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF };
                fwrite(px, 1, 3, f);
            }
            fclose(f);
        }
    }
    core->deinit(core);
    return 0;
}
