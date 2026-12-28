/* DXT1 / DXT5 encoder for sprites (built by build.sh). Tries the colours of the block and its main axis as end points, keeps the smallest error.
 * dxt1: a pixel with alpha < 128 becomes transparent (black), the others opaque; an opaque block stays in the 4-colour mode. */
#include <stdint.h>
#include <string.h>
#include <math.h>
typedef struct { int r, g, b; } C;
static inline uint16_t to565(int r, int g, int b) { return (uint16_t) (((r * 31 + 127) / 255) << 11 | ((g * 63 + 127) / 255) << 5 | ((b * 31 + 127) / 255)); }
static inline C from565(uint16_t v) { int r = v >> 11, g = v >> 5 & 63, b = v & 31; return (C) { r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2 }; }
static inline int dist(C a, C b) { int r = a.r - b.r, g = a.g - b.g, l = a.b - b.b; return 3 * r * r + 5 * g * g + 2 * l * l; }
/* couleurs uniques u[] de poids w[] ; quatre=1 : 4 couleurs, sinon 3 (+ transparent) */
static int essai(const C *u, const int *w, int n, uint16_t a, uint16_t b, int quatre, int best, uint8_t *id) {
    C p[4]; p[0] = from565(a); p[1] = from565(b); int np = quatre ? 4 : 3, e = 0;
    if (quatre) { p[2] = (C) { (2 * p[0].r + p[1].r) / 3, (2 * p[0].g + p[1].g) / 3, (2 * p[0].b + p[1].b) / 3 }; p[3] = (C) { (p[0].r + 2 * p[1].r) / 3, (p[0].g + 2 * p[1].g) / 3, (p[0].b + 2 * p[1].b) / 3 }; }
    else p[2] = (C) { (p[0].r + p[1].r) / 2, (p[0].g + p[1].g) / 2, (p[0].b + p[1].b) / 2 };
    for (int i = 0; i < n; i++) {
        int m = dist(u[i], p[0]), k = 0;
        for (int j = 1; j < np; j++) { int d = dist(u[i], p[j]); if (d < m) { m = d; k = j; } }
        id[i] = (uint8_t) k; e += m * w[i]; if (e >= best) return best;
    }
    return e;
}
static void couleur(const uint8_t *px, const uint8_t *garde, int trou, uint8_t *out) {
    C u[16]; int w[16], n = 0, at[16];
    for (int i = 0; i < 16; i++) {
        at[i] = -1; if (!garde[i]) continue;
        C c = { px[i * 4], px[i * 4 + 1], px[i * 4 + 2] }; int j = 0;
        while (j < n && (u[j].r != c.r || u[j].g != c.g || u[j].b != c.b)) j++;
        if (j == n) { u[n] = c; w[n++] = 0; }
        w[j] += garde[i]; at[i] = j;
    }
    uint16_t a = 0, b = 0; uint8_t id[16] = { 0 }, t[16]; int best = 0x7fffffff, mode = !trou;
    if (n) {
        uint16_t q[24]; int nq = 0;
        for (int i = 0; i < n; i++) { uint16_t v = to565(u[i].r, u[i].g, u[i].b); int k = 0; while (k < nq && q[k] != v) k++; if (k == nq) q[nq++] = v; }
        /* axe principal, avec un peu de marge en dehors et en dedans */
        float m[3] = { 0 }, s = 0, c[6] = { 0 };
        for (int i = 0; i < n; i++) { m[0] += u[i].r * w[i]; m[1] += u[i].g * w[i]; m[2] += u[i].b * w[i]; s += w[i]; }
        for (int k = 0; k < 3; k++) m[k] /= s;
        for (int i = 0; i < n; i++) { float x = u[i].r - m[0], y = u[i].g - m[1], z = u[i].b - m[2]; c[0] += w[i] * x * x; c[1] += w[i] * x * y; c[2] += w[i] * x * z; c[3] += w[i] * y * y; c[4] += w[i] * y * z; c[5] += w[i] * z * z; }
        float v[3] = { 1, 1, 1 };
        for (int k = 0; k < 8; k++) { float x = c[0] * v[0] + c[1] * v[1] + c[2] * v[2], y = c[1] * v[0] + c[3] * v[1] + c[4] * v[2], z = c[2] * v[0] + c[4] * v[1] + c[5] * v[2], l = sqrtf(x * x + y * y + z * z); if (l < 1e-6f) break; v[0] = x / l; v[1] = y / l; v[2] = z / l; }
        float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < n; i++) { float d = (u[i].r - m[0]) * v[0] + (u[i].g - m[1]) * v[1] + (u[i].b - m[2]) * v[2]; if (d < lo) lo = d; if (d > hi) hi = d; }
        static const float mg[3] = { 0.f, 0.06f, 0.14f };
        for (int k = 0; k < 3; k++) for (int side = 0; side < 2; side++) {
            float d = side ? hi - (hi - lo) * mg[k] : lo + (hi - lo) * mg[k]; int r[3];
            for (int j = 0; j < 3; j++) { r[j] = (int) lrintf(m[j] + v[j] * d); r[j] = r[j] < 0 ? 0 : r[j] > 255 ? 255 : r[j]; }
            uint16_t x = to565(r[0], r[1], r[2]); int z = 0; while (z < nq && q[z] != x) z++; if (z == nq && nq < 24) q[nq++] = x;
        }
        for (int i = 0; i < nq && best; i++) for (int j = i; j < nq && best; j++)
            for (int k = trou ? 0 : 1; k < 2; k++) {
                if (k && trou) continue;
                int e = essai(u, w, n, q[i], q[j], k, best, t);
                if (e < best) { best = e; a = q[i]; b = q[j]; mode = k; memcpy(id, t, 16); }
            }
        /* derniere retouche : chaque composante des extremites, d'un cran */
        for (int tour = 0; tour < 4 && best; tour++) { int mieux = 0;
            for (int k = 0; k < 12 && best; k++) { uint16_t x = a, y = b, *z = k < 6 ? &x : &y; static const int sh[3] = { 11, 5, 0 }, mx[3] = { 31, 63, 31 };
                int f = k % 6 / 2, val = *z >> sh[f] & mx[f], nv = val + (k & 1 ? 1 : -1); if (nv < 0 || nv > mx[f]) continue;
                *z = (uint16_t) ((*z & ~(mx[f] << sh[f])) | nv << sh[f]); int e = essai(u, w, n, x, y, mode, best, t);
                if (e < best) { best = e; a = x; b = y; memcpy(id, t, 16); mieux = 1; } }
            if (!mieux) break; }
    }
    /* ordre des extremites = mode ; 4 couleurs demande a > b */
    int ech = mode ? a < b : a > b;
    if (ech) { uint16_t z = a; a = b; b = z; }
    uint32_t bits = 0;
    for (int i = 0; i < 16; i++) {
        int k = at[i] < 0 ? (trou ? 3 : 0) : id[at[i]];
        if (at[i] >= 0) { if (mode && a == b) k = 0; else if (ech) k = k < 2 ? 1 - k : mode ? 5 - k : k; }
        bits |= (uint32_t) k << (2 * i);
    }
    memcpy(out, &a, 2); memcpy(out + 2, &b, 2); memcpy(out + 4, &bits, 4);
}
static void alpha5(const uint8_t *px, uint8_t *out) {
    int mn = 255, mx = 0, mn2 = 255, mx2 = 0;
    for (int i = 0; i < 16; i++) { int a = px[i * 4 + 3]; if (a < mn) mn = a; if (a > mx) mx = a; if (a > 0 && a < 255) { if (a < mn2) mn2 = a; if (a > mx2) mx2 = a; } }
    if (mn2 > mx2) mn2 = mx2 = mx;
    int best = 0x7fffffff;
    for (int m = 0; m < 2; m++) {
        int a = m ? mn2 : mx, b = m ? mx2 : mn, p[8], e = 0; uint64_t bits = 0;
        if (!m && a == b) { if (a) b = a - 1; else a = 1, b = 0; }
        p[0] = a; p[1] = b;
        if (a > b) for (int k = 1; k < 7; k++) p[k + 1] = ((7 - k) * a + k * b) / 7;
        else { for (int k = 1; k < 5; k++) p[k + 1] = ((5 - k) * a + k * b) / 5; p[6] = 0; p[7] = 255; }
        for (int i = 0; i < 16; i++) { int v = px[i * 4 + 3], bk = 0, bd = 1 << 30; for (int k = 0; k < 8; k++) { int d = (v - p[k]) * (v - p[k]); if (d < bd) { bd = d; bk = k; } } e += bd; bits |= (uint64_t) bk << (3 * i); }
        if (e < best) { best = e; out[0] = (uint8_t) a; out[1] = (uint8_t) b; for (int k = 0; k < 6; k++) out[2 + k] = (uint8_t) (bits >> (8 * k)); }
    }
}
void encoder(const uint8_t *rgba, int w, int h, int dxt5, uint8_t *out) {
    for (int y = 0; y < h; y += 4) for (int x = 0; x < w; x += 4) {
        uint8_t px[64], g[16]; int trou = 0;
        for (int j = 0; j < 4; j++) memcpy(px + 16 * j, rgba + 4 * ((size_t) (y + j) * w + x), 16);
        for (int i = 0; i < 16; i++) { int a = px[i * 4 + 3]; if (dxt5) g[i] = a ? 64 : 1; else { g[i] = a >= 128; trou |= !g[i]; } }
        if (dxt5) { alpha5(px, out); out += 8; }
        couleur(px, g, trou, out); out += 8;
    }
}
