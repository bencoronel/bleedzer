// The small icon, drawn here: SIDE x SIDE points of alpha, red, green and blue.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define SIDE 32

// Whether (x, y) is within `reach` of the line from (ax, ay) to (bx, by).
static bool by_line(float x, float y, float ax, float ay, float bx, float by, float reach) {
    float dx = bx - ax, dy = by - ay, at = ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy);
    at = at < 0 ? 0 : at > 1 ? 1 : at;
    x -= ax + at * dx, y -= ay + at * dy;
    return x * x + y * y < reach * reach;
}

// The arm of the record player, from the middle of the record, `more` thicker.
static bool on_arm(float x, float y, float more) {
    return by_line(x, y, 10.7f, -12.9f, 9.7f, -2, 1.3f + more) || by_line(x, y, 9.7f, -2, 4.7f, 3.2f, 1.3f + more)
        || by_line(x, y, 10.7f, -12.9f, 10.7f, -12.8f, 2.6f + more);
}

// The drop of assets/icons/bleedzer-small.svg without its background, as ARGB in network order. The record is see-through but for
// its label, and there is a gap around the arm.
static void icon_draw(uint8_t px[static SIDE * SIDE * 4]) {
    memset(px, 0, SIDE * SIDE * 4);
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            int red = 0, arm = 0;
            for (int s = 0; s < 16; s++) {
                float fx = (float)x + ((float)(s % 4) + .5f) / 4 - SIDE / 2.f, fy = (float)y + ((float)(s / 4) + .5f) / 4 - 20.4f;
                float r = fx * fx + fy * fy, up = 1 + fy / 19.4f; // from 0 at the tip to 1 at the middle of the disc
                float half = 10.6f * up * (3 - up * up) / 2;
                bool in = fy > 0 ? r < 10.6f * 10.6f : up > 0 && (fx < 0 ? -fx : fx) < half;
                bool drop = in && (r < 3 * 3 || r > 8 * 8);
                if (on_arm(fx, fy, 0)) arm++;
                else red += drop && !on_arm(fx, fy, 1);
            }
            uint8_t *p = px + (y * SIDE + x) * 4;
            int hit = red + arm;
            if (!hit) continue;
            p[0] = (uint8_t)(hit * 255 / 16), p[1] = 255;
            p[2] = (uint8_t)((red * 61 + arm * 244) / hit), p[3] = (uint8_t)((red * 61 + arm * 236) / hit);
        }
}
