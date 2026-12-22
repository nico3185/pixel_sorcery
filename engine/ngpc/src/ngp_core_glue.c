/* What the Mednafen NGP core expects from its frontend (libretro.c and system.c in the core's tree), for
 * a headless reference: no flash save file, no link cable, a fixed clock; and save states. */
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "mednafen/ngp/neopop.h"
#include "mednafen/ngp/gfx.h"
#include "mednafen/state.h"
#include "mednafen/state_helpers.h"
#include "mednafen/ngp/TLCS-900h/TLCS900h_registers.h"
#include "mednafen/ngp/dma.h"
#include "mednafen/ngp/sound.h"
#include "mednafen/ngp/Z80_interface.h"
#include "mednafen/ngp/interrupt.h"
#include "mednafen/ngp/mem.h"

ngpgfx_t *NGPGfx;
COLOURMODE system_colour = COLOURMODE_AUTO;

bool system_comms_read(uint8_t *buffer) { (void)buffer; return 0; }
bool system_comms_poll(uint8_t *buffer) { (void)buffer; return 0; }
void system_comms_write(uint8_t data) { (void)data; }
/* The console's language (the BIOS setting at $6F87; the cartridge shows its text in it): NGP_LANGUAGE=en|ja. Not
 * set: a replay of X.polls takes X.lang ("en"/"ja") beside it, else Japanese (the sessions recorded before it was
 * kept); a teleport / self-check run (pads files) Japanese, as measured so far; live play English (the frontend sets
 * NGP_LANGUAGE and writes the session's X.lang). Read before the BIOS's reset (mem.c's setting_ngp_language). */
extern uint32_t setting_ngp_language;
__attribute__((constructor)) static void ngp_language_init(void)
{
    const char *e = getenv("NGP_LANGUAGE"); char buf[8] = "";
    if (!(e && *e)) {
        const char *r = getenv("PS_POLL_REPLAY"), *rs = getenv("PS_RESUME");
        char rp[1200] = "";
        if (r && *r) snprintf(rp, sizeof rp, "%s", r);
        else if (rs && *rs) { snprintf(rp, sizeof rp, "%s", rs); char *c = strrchr(rp, ':'); if (c) *c = 0; }
        size_t n = strlen(rp);
        if (n > 6 && !strcmp(rp + n - 6, ".polls")) {     /* a recorded session: its language, else Japanese */
            char p[1300]; snprintf(p, sizeof p, "%.*s.lang", (int)(n - 6), rp);
            FILE *f = fopen(p, "r");
            if (f) { if (!fgets(buf, sizeof buf, f)) buf[0] = 0; fclose(f); }
        } else if (!(r && *r)) snprintf(buf, sizeof buf, "en");   /* live play (or a --level start) */
        e = buf;
    }
    setting_ngp_language = !strncmp(e, "en", 2) ? 1 : 0;
}

/* The cartridge's flash (the game's save: the levels finished, the time trials' records): NGP_FLASH=FILE, read when
 * the cartridge loads (flash.c's flash_read: the header, then the whole file again from its start), written back by
 * flash_commit (ngp_flash_commit_if_changed, the frontend). NGP_FLASH_RO=1: never written. A replay
 * (PS_POLL_REPLAY=X.polls) with an X.flash beside it starts from that copy, read-only, on the reference and the port
 * alike: the save the session was recorded with. None of these: no save, as on a blank cartridge. */
static const char *flash_path(int *ro)
{
    static char buf[1200]; const char *e = getenv("NGP_FLASH");
    *ro = getenv("NGP_FLASH_RO") && *getenv("NGP_FLASH_RO");
    if (e) return *e ? e : NULL;
    const char *r = getenv("PS_POLL_REPLAY");
    if (r && *r) {
        size_t n = strlen(r);
        if (n > 6 && !strcmp(r + n - 6, ".polls") && n < sizeof buf) {
            snprintf(buf, sizeof buf, "%.*s.flash", (int)(n - 6), r);
            FILE *f = fopen(buf, "rb");
            if (f) { fclose(f); *ro = 1; return buf; }
        }
    }
    return NULL;
}
bool system_io_flash_read(uint8_t *s, uint32_t len)
{
    int ro; const char *p = flash_path(&ro);
    FILE *f = p ? fopen(p, "rb") : NULL;
    if (!f) return 0;
    size_t got = fread(s, 1, len, f);
    fclose(f);
    return got == len;
}
bool system_io_flash_write(uint8_t *s, uint32_t len)
{
    int ro; const char *p = flash_path(&ro);
    if (!p || ro) return 1;
    char tmp[1300]; snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    bool ok = fwrite(s, 1, len, f) == len;
    ok = fclose(f) == 0 && ok;
    return ok && rename(tmp, p) == 0;
}
/* the flash written back when its contents changed (the game saved): called by the frontend every few seconds and
 * at exit, so a quit - or a crash - after a save keeps it */
uint8_t *make_flash_commit(int32_t *length);
void ngp_flash_commit_if_changed(void)
{
    static uint8_t *last; static int32_t last_n = -1;
    int32_t n = 0; uint8_t *d = make_flash_commit(&n);
    if (!d) return;
    if (n != last_n || !last || memcmp(d, last, (size_t)n)) {
        if (system_io_flash_write(d, (uint32_t)n)) { free(last); last = d; last_n = n; return; }
    }
    free(d);
}
int FLASH_StateAction(void *data, int load, int data_only) { (void)data; (void)load; (void)data_only; return 1; }

/* interrupt.c is compiled with ngpgfx_draw=ngp_gfx_draw_hook: before the core draws a scanline, ngp_line_hook (our
 * K2GE renderer, ngp_front.c) sees the same raster line; ngp_gfx_skip leaves the core's own drawing out */
void (*ngp_line_hook)(int line);
bool ngp_gfx_skip;
bool ngp_gfx_draw_hook(ngpgfx_t *gfx, void *data, bool skip)
{
   if (ngp_line_hook) ngp_line_hook(gfx->raster_line);
   return ngpgfx_draw(gfx, data, skip || ngp_gfx_skip);
}

/* the K2GE's address space as the CPU reads it, for our renderer; the core reads plane 1's mono palette registers
 * $8109-$810B one register early ($8108 gives the first shade): read where the shades were written */
uint8_t ngp_k2ge_read(uint32_t a)
{
   if (a >= 0x8109 && a <= 0x810B) a--;
   return ngpgfx_read8(NGPGfx, a);
}

/* rtc.c is compiled with time=ngp_fixed_time, localtime=gmtime: 2000-01-01 00:00:00 */
time_t ngp_fixed_time(time_t *t) { time_t v = 946684800; if (t) *t = v; return v; }

/* Save states: the frontend's StateAction, as libretro.c has it */
extern uint8_t CPUExRAM[16384];
extern bool FlashStatusEnable;
int BIOSHLE_StateAction(void *data, int load, int data_only);
int MDFNNGPCDMA_StateAction(void *data, int load, int data_only);
int int_timer_StateAction(void *data, int load, int data_only);
void RecacheFRM(void);
int32_t ngp_z80_runtime;
void StateAction(StateMem *sm, int load, int data_only)
{
   SFORMAT StateRegs[] = {
      SFVARN(ngp_z80_runtime, "z80_runtime"),
      SFARRAY(CPUExRAM, 16384),
      SFVARN_BOOL(FlashStatusEnable, "FlashStatusEnable"),
      SFEND
   };
   SFORMAT TLCS_StateRegs[] = {
      { &pc, (uint32_t)sizeof(pc), MDFNSTATE_RLSB, "PC" },
      { &sr, (uint32_t)sizeof(sr), MDFNSTATE_RLSB, "SR" },
      { &f_dash, (uint32_t)sizeof(f_dash), MDFNSTATE_RLSB, "F_DASH" },
      { gpr, (uint32_t)(4 * sizeof(uint32_t)), MDFNSTATE_RLSB32, "GPR" },
      { gprBank[0], (uint32_t)(4 * sizeof(uint32_t)), MDFNSTATE_RLSB32, "GPRB0" },
      { gprBank[1], (uint32_t)(4 * sizeof(uint32_t)), MDFNSTATE_RLSB32, "GPRB1" },
      { gprBank[2], (uint32_t)(4 * sizeof(uint32_t)), MDFNSTATE_RLSB32, "GPRB2" },
      { gprBank[3], (uint32_t)(4 * sizeof(uint32_t)), MDFNSTATE_RLSB32, "GPRB3" },
      { 0, 0, 0, 0 }
   };
   MDFNSS_StateAction(sm, load, data_only, StateRegs, "MAIN", false);
   MDFNSS_StateAction(sm, load, data_only, TLCS_StateRegs, "TLCS", false);
   MDFNNGPCDMA_StateAction(sm, load, data_only);
   MDFNNGPCSOUND_StateAction(sm, load, data_only);
   ngpgfx_StateAction(NGPGfx, sm, load, data_only);
   MDFNNGPCZ80_StateAction(sm, load, data_only);
   int_timer_StateAction(sm, load, data_only);
   BIOSHLE_StateAction(sm, load, data_only);
   if (load) { RecacheFRM(); changedSP(); }
}

/* the whole machine into a buffer (malloc'd, *len bytes) / back */
uint8_t *ngp_state_save(size_t *len)
{
   StateMem st; memset(&st, 0, sizeof st);
   st.data = malloc(1 << 20); st.malloced = 1 << 20;
   MDFNSS_SaveSM(&st, 0, 0, NULL, NULL, NULL);
   *len = st.len;
   return st.data;
}
void ngp_state_load(const uint8_t *data, size_t len)
{
   StateMem st; memset(&st, 0, sizeof st);
   st.data = (uint8_t *)data; st.len = len;
   MDFNSS_LoadSM(&st, 0, 0);
}
