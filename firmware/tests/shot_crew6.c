/* Screenshot of all six Kiro Crew session fish (day and night) as PPM files; builds against the 0.3.x and the 0.4.0 sources
 * (only public calls that exist in both), so the before / after pictures come from the same scene.
 *   shot_crew6 <out dir>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aq_crew.h"
#include "aq_crew_fx.h"
#include "aq_render.h"
#include "aq_world.h"

static void state(aq_crew_t *c, uint32_t now, int slot, const char *st, const char *title, int rev)
{
    char j[300], f[400], r[400];

    snprintf(j, sizeof(j), "{\"v\":1,\"seq\":%d,\"type\":\"state\",\"payload\":{\"slot\":%d,\"st\":\"%s\",\"title\":\"%s\",\"tool\":\"\",\"rev\":%d}}", rev, slot, st, title, rev);
    snprintf(f, sizeof(f), "%s*%02X", j, (unsigned)aq_crew_xor(j, strlen(j)));
    (void)aq_crew_line(c, f, now, "0.0.0", r, sizeof(r));
}

static void ppm(const char *dir, const char *name, const uint16_t *fb)
{
    char path[256];

    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        return;
    }
    fprintf(fp, "P6\n%d %d\n255\n", AQ_W, AQ_H);
    for (int i = 0; i < AQ_W * AQ_H; i++) {
        uint16_t c    = fb[i];
        uint8_t  p[3] = {(uint8_t)(((c >> 11) & 31) << 3), (uint8_t)(((c >> 5) & 63) << 2), (uint8_t)((c & 31) << 3)};
        fwrite(p, 1, 3, fp);
    }
    fclose(fp);
}

int main(int argc, char **argv)
{
    static uint16_t fb[AQ_W * AQ_H];
    static const char *const st[6] = {"running", "running", "idle", "idle", "waiting", "idle"};
    const char *dir = argc > 1 ? argv[1] : ".";

    if (aq_render_init(malloc) != 0) {
        return 1;
    }
    for (int night = 0; night < 2; night++) {
        aq_world_t   w;
        aq_crew_t    c;
        aq_crew_fx_t fx;
        uint32_t     now = 1000;

        aq_world_init(&w, 3);
        aq_crew_init(&c);
        aq_crew_enable(&c, 1);
        aq_crew_fx_init(&fx);
        w.night  = night;
        w.nightf = (float)night;
        for (int i = 0; i < 6; i++) {
            state(&c, now, i, st[i], "task", i + 1);
        }
        for (int i = 0; i < 100; i++, now += 50) {
            aq_world_step(&w, 0.05F);
            aq_crew_fx_step(&fx, &c, now, &w, 0.05F);
        }
        aq_view_t v = {0};
        v.feed_mark = -1.0F;
        v.time      = w.time;
        aq_render_frame(fb, &w, &v);
        aq_crew_fx_draw(&fx, &c, &w, now, fb, 0, w.nightf);
        ppm(dir, night ? "crew6_night" : "crew6_day", fb);
    }
    return 0;
}
