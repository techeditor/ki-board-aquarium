/* Tests of the 0.2.6 Kiro hem wave (included by test_host.c): the hem moves with a smooth sub-pixel shear, so the left and right
 * outline edges of neighbouring rows never tear (0.2.5 shifted whole rows by -1/0/+1 px alternately). */

#include "aq_kiro_assets.h"

/* sub-pixel position where the alpha of row y crosses 128, from the left (right = 0) or from the right (right = 1); -1 = no coverage */
static float kiro_edge(const uint8_t *al, int y, int right)
{
    const uint8_t *r = al + y * AQ_KIRO_W;

    for (int i = 0; i < AQ_KIRO_W - 1; i++) {
        int a = right ? AQ_KIRO_W - 1 - i : i, b = right ? a - 1 : a + 1;
        if (r[a] < 128 && r[b] >= 128 && !right) {
            return (float)a + (128.0F - (float)r[a]) / (float)(r[b] - r[a]);
        }
        if (right && r[a] < 128 && r[b] >= 128) {
            return (float)a - (128.0F - (float)r[a]) / (float)(r[b] - r[a]);
        }
    }
    return -1.0F;
}

static void test_kiro_hem(void)
{
    for (int t = 0; t < 2; t++) {
        for (int f = 0; f < AQ_KIRO_HEM; f++) {
            const uint8_t *a = aq_kiro_al[t][f], *b = aq_kiro_al[t][(f + 1) % AQ_KIRO_HEM];
            for (int side = 0; side < 2; side++) {
                float prev = 0.0F;
                int   have = 0;
                for (int y = 0; y < AQ_KIRO_H; y++) {
                    float ea = kiro_edge(a, y, side), eb = kiro_edge(b, y, side);
                    if (ea < 0.0F || eb < 0.0F) {
                        have = 0;
                        continue;
                    }
                    float d = ea - eb; /* how far this row moved between two consecutive frames */
                    CHECK(fabsf(d) <= 2.0F); /* the frame to frame step is small (hem tip moves 1.6 px max) */
                    if (have) {
                        CHECK(fabsf(d - prev) <= 1.0F); /* ... and rows next to each other move alike: no tear */
                    }
                    prev = d;
                    have = 1;
                }
            }
            for (int y = 0; y < 30; y++) { /* above the hem nothing moves (the night glow blur reaches ~6 rows up from it) */
                CHECK(memcmp(a + y * AQ_KIRO_W, aq_kiro_al[t][0] + y * AQ_KIRO_W, AQ_KIRO_W) == 0);
            }
        }
    }
}
