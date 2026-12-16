// SPDX-License-Identifier: GPL-3.0-or-later
// mtgain: the AAC-LC audio of a plain MP4 (ftyp + moov + mdat, as ytfetch.py writes them) made louder or quieter in
// place by whole global_gain steps, and/or its loudness measured. MyTube service 0.1.18, README.md.
//
//   mtgain [--measure] [--gain N] FILE
//
// --gain N: every frame's global_gain (each channel's) moved by N (-60..60); one step is 2^(1/4) in amplitude,
//   1.505 dB. The scalefactors are coded as differences from it, so the whole spectrum moves with it: no decoding,
//   no re-encoding, the same bytes elsewhere and the same size (aacgain's way). A frame whose scalefactors would leave
//   0..255 (or its noise energies -155..100) moves as far as they allow ("clamped").
// --measure: the integrated loudness before any gain, ITU-R BS.1770 (K weighting, 400 ms blocks every 100 ms,
//   -70 LKFS and -10 LU gates) on the dequantized MDCT spectrum instead of decoded samples (TDAC keeps the energy),
//   calibrated against ffmpeg's ebur128 (test/test_mtgain.py, within ~0.5 LU on real YouTube audio).
// Prints one JSON line: {"frames","bad","lkfs","gain","changed","clamped","silent"[,"error"]} (silent: nothing to move). Exit 0; 3 when it cannot (not
// AAC-LC, SBR, more than 1 % of the frames unreadable: the file is left as it was); 2 usage; 1 I/O.
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "aac_tables.h"

enum { ZERO_HCB = 0, NOISE_HCB = 13, INTENSITY_HCB2 = 14, INTENSITY_HCB = 15 };
enum { EIGHT_SHORT = 2 };
enum { ID_SCE, ID_CPE, ID_CCE, ID_LFE, ID_DSE, ID_PCE, ID_FIL, ID_END };
enum { EXT_SBR_DATA = 13, EXT_SBR_DATA_CRC = 14 };
#define MAX_CH 16
#define MAX_ESC 8191

/* ---------------------------------------------------------------- Huffman decoding: one lookup per codeword */

// tab[peek(PRIM)] = idx << 5 | len for codes up to PRIM bits; LONG for a prefix of longer ones (looked up in the
// short list of those); 0: no such code. A full table for the scalefactors' 19 bits (1 MB) missed the cache.
#define PRIM 10
#define LONG 31
typedef struct { uint16_t tab[1 << PRIM]; int max, nlong; uint32_t lcode[128]; uint8_t llen[128]; uint16_t lidx[128]; } Vlc;
static Vlc vlc[12], vlc_sf;

static int vlc_build(Vlc *v, const uint32_t *codes32, const uint16_t *codes16, const uint8_t *bits, int n) {
    v->max = 0;
    v->nlong = 0;
    for (int i = 0; i < n; i++) if (bits[i] > v->max) v->max = bits[i];
    for (int i = 0; i < n; i++) {
        uint32_t c = codes32 ? codes32[i] : codes16[i];
        int l = bits[i];
        if (l > PRIM) {
            if (v->nlong == 128) return -1;
            v->lcode[v->nlong] = c; v->llen[v->nlong] = (uint8_t)l; v->lidx[v->nlong++] = (uint16_t)i;
            uint32_t at = c >> (l - PRIM);
            if (v->tab[at] && (v->tab[at] & 31) != LONG) return -1;   // not prefix-free: a wrong table
            v->tab[at] = LONG;
            continue;
        }
        int sh = PRIM - l;
        for (uint32_t k = 0; k < (1u << sh); k++) {
            uint32_t at = (c << sh) | k;
            if (v->tab[at]) return -1;
            v->tab[at] = (uint16_t)(i << 5 | l);
        }
    }
    return 0;
}

// each spectral codeword's values (unsigned books: magnitudes), how many are not zero (sign bits follow), and
// for book 11 which of its two are 16 (an escape follows)
static int8_t cbv[12][289][4];
static uint8_t cbnz[12][289], cbesc[289];

static int vlc_init(void) {
    for (int cb = 1; cb <= 11; cb++) {
        if (vlc_build(&vlc[cb], NULL, aac_codes[cb], aac_bits[cb], aac_cb_size[cb])) return -1;
        int mod = cb <= 4 ? 3 : cb <= 6 ? 9 : cb <= 8 ? 8 : cb <= 10 ? 13 : 17;
        int off = cb <= 2 ? 1 : cb <= 4 ? 0 : cb <= 6 ? 4 : 0;
        for (int idx = 0; idx < aac_cb_size[cb]; idx++) {
            int8_t *v = cbv[cb][idx];
            if (cb < 5) {
                v[0] = (int8_t)(idx / 27 - off); v[1] = (int8_t)(idx / 9 % 3 - off);
                v[2] = (int8_t)(idx / 3 % 3 - off); v[3] = (int8_t)(idx % 3 - off);
            } else {
                v[0] = (int8_t)(idx / mod - off); v[1] = (int8_t)(idx % mod - off);
            }
            for (int i = 0; i < (cb < 5 ? 4 : 2); i++) cbnz[cb][idx] += v[i] != 0;
            if (cb == 11) cbesc[idx] = (uint8_t)((v[0] == 16) | (v[1] == 16) << 1);
        }
    }
    return vlc_build(&vlc_sf, aac_sf_codes, NULL, aac_sf_bits, 121);
}

/* ---------------------------------------------------------------- bits */

// p has at least 8 readable bytes past `bytes` (zeros: frame() reads from a padded copy); pos never passes the end
typedef struct { const uint8_t *p; size_t bytes, pos; int over; } Bits;

static inline uint32_t peek(Bits *b, int n) {   // n <= 25
    uint64_t w;
    memcpy(&w, b->p + (b->pos >> 3), 8);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    w = __builtin_bswap64(w);   // the bits are big-endian (the unit: x86-64)
#endif
    return (uint32_t)((w << (b->pos & 7)) >> (64 - n));
}
static inline void skip(Bits *b, size_t n) {
    if (n > b->bytes * 8 - b->pos) { b->over = 1; b->pos = b->bytes * 8; }
    else b->pos += n;
}
static inline uint32_t get(Bits *b, int n) {
    if (!n) return 0;
    uint32_t v = peek(b, n);
    skip(b, n);
    return v;
}
static inline int huff(Bits *b, const Vlc *v) {
    uint16_t e = v->tab[peek(b, PRIM)];
    if (e && (e & 31) != LONG) {
        skip(b, e & 31);
        return e >> 5;
    }
    if (e) {
        uint32_t w = peek(b, v->max);
        for (int i = 0; i < v->nlong; i++)
            if (w >> (v->max - v->llen[i]) == v->lcode[i]) {
                skip(b, v->llen[i]);
                return v->lidx[i];
            }
    }
    b->over = 1;
    return -1;
}

/* ---------------------------------------------------------------- the stream's setup and K weighting */

typedef struct {
    int sfi, channels;
    double kw_long[1024], kw_short[128];   // K weighting's power gain at each MDCT bin's centre
    int measure;
    double pow83[MAX_ESC + 16];          // |q|^(8/3): a quantized value's energy before its scalefactor
    double sfpow[256];                   // 2^((sf - 100) / 2): a scalefactor's energy gain
} Stream;

static double biquad_pow(const double b[3], const double a[3], double w) {
    // |H(e^jw)|^2 of b0 + b1 z^-1 + b2 z^-2 over a0 + a1 z^-1 + a2 z^-2
    double c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    double nr = b[0] + b[1] * c1 + b[2] * c2, ni = -(b[1] * s1 + b[2] * s2);
    double dr = a[0] + a[1] * c1 + a[2] * c2, di = -(a[1] * s1 + a[2] * s2);
    return (nr * nr + ni * ni) / (dr * dr + di * di);
}

static void k_weights(Stream *s) {
    // BS.1770's two filters for any rate (the 48 kHz coefficients' analog prototypes, as libebur128 derives them)
    double fs = aac_rates[s->sfi];
    double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
    double K = tan(M_PI * f0 / fs), Vh = pow(10.0, G / 20.0), Vb = pow(Vh, 0.4996667741545416);
    double a0 = 1.0 + K / Q + K * K;
    double pb[3] = { (Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0 };
    double pa[3] = { 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0 };
    f0 = 38.13547087602444; Q = 0.5003270373238773; K = tan(M_PI * f0 / fs);
    double rb[3] = { 1.0, -2.0, 1.0 };
    double ra[3] = { 1.0, 2.0 * (K * K - 1.0) / (1.0 + K / Q + K * K), (1.0 - K / Q + K * K) / (1.0 + K / Q + K * K) };
    for (int k = 0; k < 1024; k++) {
        double w = M_PI * (k + 0.5) / 1024;
        s->kw_long[k] = biquad_pow(pb, pa, w) * biquad_pow(rb, ra, w);
    }
    for (int k = 0; k < 128; k++) {
        double w = M_PI * (k + 0.5) / 128;
        s->kw_short[k] = biquad_pow(pb, pa, w) * biquad_pow(rb, ra, w);
    }
    for (int q = 0; q < MAX_ESC + 16; q++) s->pow83[q] = pow(q, 8.0 / 3.0);
    for (int i = 0; i < 256; i++) s->sfpow[i] = pow(2.0, 0.5 * (i - 100));
}

/* ---------------------------------------------------------------- one channel's stream (ICS) */

typedef struct {
    int ws, max_sfb, groups, glen[8], num_swb;
    const uint16_t *swb;
} IcsInfo;

typedef struct {
    IcsInfo info;
    uint8_t cb[8][64];
    int sf[8][64];
    size_t gg_pos;
    int gg, sf_min, sf_max, nrg_min, nrg_max;
    int32_t q[1024];
    double e[8][64];   // K-weighted energy of each group's band (all its windows)
} Ics;

static int ics_info(Bits *b, const Stream *s, IcsInfo *in) {
    if (get(b, 1)) return -1;   // reserved
    in->ws = get(b, 2);
    get(b, 1);                  // window shape
    if (in->ws == EIGHT_SHORT) {
        in->max_sfb = get(b, 4);
        int grouping = get(b, 7);
        in->groups = 1;
        in->glen[0] = 1;
        for (int i = 6; i >= 0; i--) {
            if (grouping >> i & 1) in->glen[in->groups - 1]++;
            else in->glen[in->groups++] = 1;
        }
        in->swb = aac_swb_128[s->sfi];
        in->num_swb = aac_num_swb_128[s->sfi];
    } else {
        in->max_sfb = get(b, 6);
        in->groups = 1;
        in->glen[0] = 1;
        if (get(b, 1)) return -1;   // predictor data: Main / LTP, not LC
        in->swb = aac_swb_1024[s->sfi];
        in->num_swb = aac_num_swb_1024[s->sfi];
    }
    return in->max_sfb > in->num_swb || b->over ? -1 : 0;
}

// global_gain, [ics_info], section, scalefactors, pulse, TNS, spectral data; the quantized values into c->q
static int ics(Bits *b, const Stream *s, Ics *c, int common) {
    c->gg_pos = b->pos;
    c->gg = get(b, 8);
    if (!common && ics_info(b, s, &c->info)) return -1;
    const IcsInfo *in = &c->info;
    int lng = in->ws != EIGHT_SHORT;
    // section data
    int sbits = lng ? 5 : 3, esc = (1 << sbits) - 1;
    for (int g = 0; g < in->groups; g++) {
        int k = 0;
        while (k < in->max_sfb) {
            int cb = get(b, 4), len = 0, inc;
            if (cb == 12) return -1;
            while ((inc = get(b, sbits)) == esc) {
                len += esc;
                if (b->over) return -1;
            }
            len += inc;
            if (k + len > in->max_sfb || b->over) return -1;
            if (!len) return -1;
            while (len--) c->cb[g][k++] = (uint8_t)cb;
        }
    }
    // scalefactors (and intensity positions, noise energies)
    int off_sf = c->gg, off_is = 0, off_nrg = c->gg - 90, noise_first = 1;
    c->sf_min = 256; c->sf_max = -1; c->nrg_min = 1000; c->nrg_max = -1000;
    for (int g = 0; g < in->groups; g++) {
        for (int k = 0; k < in->max_sfb; k++) {
            int cb = c->cb[g][k];
            if (cb == ZERO_HCB) { c->sf[g][k] = 0; continue; }
            if (cb == INTENSITY_HCB || cb == INTENSITY_HCB2) {
                int d = huff(b, &vlc_sf);
                if (d < 0) return -1;
                off_is += d - 60;
                c->sf[g][k] = off_is;
            } else if (cb == NOISE_HCB) {
                if (noise_first) { off_nrg += (int)get(b, 9) - 256; noise_first = 0; }
                else {
                    int d = huff(b, &vlc_sf);
                    if (d < 0) return -1;
                    off_nrg += d - 60;
                }
                c->sf[g][k] = off_nrg;
                if (off_nrg < c->nrg_min) c->nrg_min = off_nrg;
                if (off_nrg > c->nrg_max) c->nrg_max = off_nrg;
            } else {
                int d = huff(b, &vlc_sf);
                if (d < 0) return -1;
                off_sf += d - 60;
                if (off_sf < 0 || off_sf > 255) return -1;   // decoders refuse it too
                c->sf[g][k] = off_sf;
                if (off_sf < c->sf_min) c->sf_min = off_sf;
                if (off_sf > c->sf_max) c->sf_max = off_sf;
            }
        }
    }
    // pulse data (long windows only)
    int npulse = 0, ppos[4], pamp[4];
    if (get(b, 1)) {
        if (!lng) return -1;
        npulse = get(b, 2) + 1;
        int start = get(b, 6);
        if (start >= in->num_swb) return -1;
        int pos = in->swb[start];
        for (int i = 0; i < npulse; i++) {
            pos += get(b, 5);
            if (pos > 1023) return -1;
            ppos[i] = pos;
            pamp[i] = get(b, 4);
        }
    }
    // TNS
    if (get(b, 1)) {
        int nwin = lng ? 1 : 8;
        for (int w = 0; w < nwin; w++) {
            int nf = get(b, lng ? 2 : 1), res = 0;
            if (nf) res = get(b, 1);
            for (int f = 0; f < nf; f++) {
                get(b, lng ? 6 : 4);
                int order = get(b, lng ? 5 : 3);
                if (order > (lng ? 12 : 7)) return -1;
                if (order) {
                    get(b, 1);
                    int comp = get(b, 1);
                    skip(b, (size_t)order * (3 + res - comp));
                }
            }
        }
    }
    if (get(b, 1)) return -1;   // gain control: SSR only
    if (b->over) return -1;
    // spectral data: only walked past for a gain (signs skipped, escapes read); kept in c->q for a measure
    if (s->measure) memset(c->q, 0, sizeof c->q);
    int win0 = 0;
    for (int g = 0; g < in->groups; g++) {
        for (int k = 0; k < in->max_sfb; k++) {
            int cb = c->cb[g][k], width = in->swb[k + 1] - in->swb[k], span = width * in->glen[g];
            if (cb == ZERO_HCB || cb >= NOISE_HCB) continue;
            int dim = cb < 5 ? 4 : 2, uns = !(cb == 1 || cb == 2 || cb == 5 || cb == 6);
            const Vlc *vl = &vlc[cb];
            for (int j = 0; j < span; j += dim) {
                int idx = huff(b, vl);
                if (idx < 0) return -1;
                int nz = cbnz[cb][idx], esc = cb == 11 ? cbesc[idx] : 0;
                if (!s->measure) {
                    if (uns && nz) skip(b, (size_t)nz);
                    for (; esc; esc >>= 1) {
                        if (!(esc & 1)) continue;
                        int n = 0;
                        while (get(b, 1)) {
                            if (++n > 8 || b->over) return -1;
                        }
                        skip(b, (size_t)n + 4);
                    }
                    continue;
                }
                int v[4];
                for (int i = 0; i < dim; i++) v[i] = cbv[cb][idx][i];
                if (uns && nz) {
                    uint32_t sg = get(b, nz);
                    for (int i = 0; i < dim; i++)
                        if (v[i] && (sg >> --nz & 1)) v[i] = -v[i];
                }
                for (int i = 0; esc; i++, esc >>= 1) {
                    if (!(esc & 1)) continue;
                    int n = 0;
                    while (get(b, 1)) {
                        if (++n > 8 || b->over) return -1;
                    }
                    int m = (1 << (n + 4)) + (int)get(b, n + 4);
                    v[i] = v[i] < 0 ? -m : m;
                }
                for (int i = 0; i < dim; i++) {
                    int jj = j + i, w = win0 + jj / width, bin = in->swb[k] + jj % width;
                    c->q[lng ? bin : w * 128 + bin] = v[i];
                }
            }
            if (b->over) return -1;
        }
        win0 += in->glen[g];
    }
    // band energies (K-weighted), for the loudness
    if (!s->measure) return 0;
    for (int i = 0; i < npulse; i++) c->q[ppos[i]] += c->q[ppos[i]] > 0 ? pamp[i] : -pamp[i];
    win0 = 0;
    for (int g = 0; g < in->groups; g++) {
        for (int k = 0; k < in->max_sfb; k++) {
            int cb = c->cb[g][k], lo = in->swb[k], hi = in->swb[k + 1];
            const double *kw = lng ? s->kw_long : s->kw_short;
            double e = 0;
            if (cb == NOISE_HCB) {   // each window's band holds this much noise energy
                double m = 0;
                for (int i = lo; i < hi; i++) m += kw[i];
                e = in->glen[g] * pow(2.0, 0.5 * c->sf[g][k]) * m / (hi - lo);
            } else if (cb != ZERO_HCB && cb < NOISE_HCB) {
                for (int w = win0; w < win0 + in->glen[g]; w++)
                    for (int i = lo; i < hi; i++) {
                        int q = c->q[lng ? i : w * 128 + i];
                        if (q) e += kw[i] * s->pow83[q < 0 ? -q : q];
                    }
                e *= s->sfpow[c->sf[g][k]];
            }
            c->e[g][k] = lng ? e : 8 * e;   // a short window's coefficients carry 1/8 of a long one's energy each
        }
        win0 += in->glen[g];
    }
    return 0;
}

static double ics_energy(const Ics *c) {
    double t = 0;
    for (int g = 0; g < c->info.groups; g++)
        for (int k = 0; k < c->info.max_sfb; k++) t += c->e[g][k];
    return t;
}

/* ---------------------------------------------------------------- one frame (raw_data_block) */

typedef struct {
    size_t gg_pos[MAX_CH];
    int gg[MAX_CH];
    int n, lo, hi;      // global_gain fields (where, what), and how far all of them may move
    double energy;      // weighted, summed over the channels (BS.1770 channel weights)
    int sbr;
} Frame;

static Ics ics_a, ics_b;

static void bounds(Frame *f, const Ics *c) {
    // no band reads global_gain (all zero, or intensity positions only): left as it is (ytfetch's silent frames
    // have it 0, with no room to go down)
    if (c->sf_max < 0 && c->nrg_max == -1000) return;
    if (f->n < MAX_CH) { f->gg_pos[f->n] = c->gg_pos; f->gg[f->n] = c->gg; }
    f->n++;
    int lo = -c->gg, hi = 255 - c->gg;
    if (c->sf_max >= 0) { if (-c->sf_min > lo) lo = -c->sf_min; if (255 - c->sf_max < hi) hi = 255 - c->sf_max; }
    if (c->nrg_max > -1000) { if (-155 - c->nrg_min > lo) lo = -155 - c->nrg_min; if (100 - c->nrg_max < hi) hi = 100 - c->nrg_max; }
    if (lo > f->lo) f->lo = lo;
    if (hi < f->hi) f->hi = hi;
}

#define FRAME_MAX 32768
static uint8_t fbuf[FRAME_MAX + 8];

static int frame(const Stream *s, const uint8_t *p, size_t n, Frame *f) {
    if (n > FRAME_MAX) return -1;
    memcpy(fbuf, p, n);
    memset(fbuf + n, 0, 8);
    Bits b = { fbuf, n, 0, 0 };
    f->n = 0; f->lo = -255; f->hi = 255; f->energy = 0; f->sbr = 0;
    int cpe_seen = 0, id;
    while ((id = get(&b, 3)) != ID_END) {
        if (b.over) return -1;
        switch (id) {
        case ID_SCE:
        case ID_LFE:
            get(&b, 4);
            if (ics(&b, s, &ics_a, 0)) return -1;
            bounds(f, &ics_a);
            if (id == ID_SCE && s->measure) f->energy += ics_energy(&ics_a);
            break;
        case ID_CPE: {
            get(&b, 4);
            int common = get(&b, 1), ms = 0;
            uint8_t used[8][64];
            if (common) {
                if (ics_info(&b, s, &ics_a.info)) return -1;
                ics_b.info = ics_a.info;
                ms = get(&b, 2);
                if (ms == 3) return -1;
                if (ms == 1)
                    for (int g = 0; g < ics_a.info.groups; g++)
                        for (int k = 0; k < ics_a.info.max_sfb; k++) used[g][k] = (uint8_t)get(&b, 1);
            }
            if (ics(&b, s, &ics_a, common) || ics(&b, s, &ics_b, common)) return -1;
            bounds(f, &ics_a);
            bounds(f, &ics_b);
            if (s->measure) {
                // L = M + S, R = M - S: L^2 + R^2 = 2 (M^2 + S^2); an intensity band is the left one's, scaled
                double t = 0, w = cpe_seen ? 1.41 : 1.0;   // the second pair: the surrounds (5.1)
                const IcsInfo *in = &ics_a.info;
                for (int g = 0; g < in->groups; g++)
                    for (int k = 0; k < in->max_sfb; k++) {
                        int cb2 = ics_b.cb[g][k];
                        double el = ics_a.e[g][k], er = ics_b.e[g][k];
                        if (cb2 == INTENSITY_HCB || cb2 == INTENSITY_HCB2) er = el * pow(2.0, -0.5 * ics_b.sf[g][k]);
                        else if (common && (ms == 2 || (ms == 1 && used[g][k])) && ics_a.cb[g][k] < NOISE_HCB && cb2 < NOISE_HCB) {
                            el *= 2; er *= 2;
                        }
                        t += el + er;
                    }
                f->energy += w * t;
            }
            cpe_seen = 1;
            break;
        }
        case ID_DSE: {
            get(&b, 4);
            int align = get(&b, 1), cnt = get(&b, 8);
            if (cnt == 255) cnt += get(&b, 8);
            if (align) skip(&b, (8 - (b.pos & 7)) & 7);
            skip(&b, (size_t)cnt * 8);
            break;
        }
        case ID_FIL: {
            int cnt = get(&b, 4);
            if (cnt == 15) cnt += (int)get(&b, 8) - 1;
            if (cnt > 0) {
                int type = peek(&b, 4);
                if (type == EXT_SBR_DATA || type == EXT_SBR_DATA_CRC) f->sbr = 1;
            }
            skip(&b, (size_t)cnt * 8);
            break;
        }
        default:   // CCE, PCE: not met in YouTube's AAC-LC; the frame is left alone
            return -1;
        }
        if (b.over) return -1;
    }
    return b.over || (b.pos + 7) / 8 > n ? -1 : 0;
}

static void put8(uint8_t *p, size_t pos, int v) {
    for (int i = 0; i < 8; i++, pos++) {
        uint8_t m = (uint8_t)(0x80 >> (pos & 7));
        if (v >> (7 - i) & 1) p[pos >> 3] |= m;
        else p[pos >> 3] &= (uint8_t)~m;
    }
}

/* ---------------------------------------------------------------- MP4: the audio track's samples */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }

typedef struct { const uint8_t *p; size_t n; } Span;

// the first child box of type t in [p, p+n), its payload
static int child(Span in, const char *t, Span *out) {
    size_t i = 0;
    while (i + 8 <= in.n) {
        uint64_t sz = be32(in.p + i);
        size_t hdr = 8;
        if (sz == 1) { if (i + 16 > in.n) return -1; sz = be64(in.p + i + 8); hdr = 16; }
        else if (sz == 0) sz = in.n - i;
        if (sz < hdr || i + sz > in.n) return -1;
        if (!memcmp(in.p + i + 4, t, 4)) { out->p = in.p + i + hdr; out->n = (size_t)sz - hdr; return 0; }
        i += (size_t)sz;
    }
    return -1;
}

static int path(Span in, const char *const *ts, Span *out) {
    for (; *ts; ts++) { if (child(in, *ts, &in)) return -1; }
    *out = in;
    return 0;
}

static size_t desc_len(const uint8_t *p, size_t n, size_t *i) {
    size_t len = 0;
    for (int k = 0; k < 4 && *i < n; k++) {
        uint8_t c = p[(*i)++];
        len = len << 7 | (c & 0x7f);
        if (!(c & 0x80)) break;
    }
    return len;
}

// AudioSpecificConfig from an mp4a sample entry: -1, or 0 with sfi and channels set (AAC-LC, 1024 frames, no SBR)
static int asc(Span mp4a, Stream *s, const char **why) {
    *why = "not AAC-LC";
    if (mp4a.n < 28) return -1;
    Span kids = { mp4a.p + 28, mp4a.n - 28 }, esds;
    if (child(kids, "esds", &esds) || esds.n < 4) return -1;
    const uint8_t *p = esds.p + 4;
    size_t n = esds.n - 4, i = 0;
    if (i >= n || p[i++] != 3) return -1;
    desc_len(p, n, &i);
    if (i + 3 > n) return -1;
    uint8_t fl = p[i + 2];
    i += 3;
    if (fl & 0x80) i += 2;
    if (fl & 0x40) { if (i >= n) return -1; i += 1 + p[i]; }
    if (fl & 0x20) i += 2;
    if (i >= n || p[i++] != 4) return -1;
    desc_len(p, n, &i);
    if (i + 13 > n || p[i] != 0x40) return -1;   // MPEG-4 audio
    i += 13;
    if (i >= n || p[i++] != 5) return -1;
    size_t len = desc_len(p, n, &i);
    if (i + len > n || len < 2 || len > 64) return -1;
    uint8_t cfg[64 + 8] = { 0 };
    memcpy(cfg, p + i, len);
    Bits b = { cfg, len, 0, 0 };
    int aot = get(&b, 5);
    if (aot == 31) aot = 32 + get(&b, 6);
    int sfi = get(&b, 4);
    if (sfi == 15) {
        uint32_t hz = get(&b, 24), k;
        for (k = 0; k < 13 && aac_rates[k] != hz; k++) {}
        if (k == 13) return -1;
        sfi = (int)k;
    }
    if (sfi > 12) return -1;
    int ch = get(&b, 4);
    if (aot == 5 || aot == 29) { *why = "SBR"; return -1; }
    if (aot != 2) return -1;
    if (get(&b, 1)) { *why = "960-sample frames"; return -1; }
    if (get(&b, 1)) get(&b, 14);
    get(&b, 1);
    if (!ch) { *why = "channel layout in a PCE"; return -1; }
    // an explicit backward-compatible SBR signal after it
    if (len * 8 >= b.pos + 16 && peek(&b, 11) == 0x2b7) {
        skip(&b, 11);
        if (get(&b, 5) == 5 && get(&b, 1)) { *why = "SBR"; return -1; }
    }
    s->sfi = sfi;
    s->channels = ch;
    return 0;
}

typedef struct { uint64_t *off; uint32_t *size; size_t n; } Samples;

static int samples(Span file, Stream *s, Samples *out, const char **why) {
    Span moov, trak;
    *why = "no moov";
    if (child(file, "moov", &moov)) return -1;
    *why = "no audio track";
    size_t i = 0;
    Span stbl = { 0, 0 };
    while (i + 8 <= moov.n) {   // the first trak whose handler is soun
        uint32_t sz = be32(moov.p + i);
        if (sz < 8 || i + sz > moov.n) return -1;
        if (!memcmp(moov.p + i + 4, "trak", 4)) {
            trak.p = moov.p + i + 8; trak.n = sz - 8;
            Span hdlr;
            static const char *const ph[] = { "mdia", "hdlr", NULL };
            static const char *const ps[] = { "mdia", "minf", "stbl", NULL };
            if (!path(trak, ph, &hdlr) && hdlr.n >= 12 && !memcmp(hdlr.p + 8, "soun", 4) && !path(trak, ps, &stbl)) break;
            stbl.p = NULL;
        }
        i += sz;
    }
    if (!stbl.p) return -1;
    Span stsd, stsz, stsc, stco;
    int co64 = 0;
    *why = "no sample table";
    if (child(stbl, "stsd", &stsd) || child(stbl, "stsz", &stsz) || child(stbl, "stsc", &stsc)) return -1;
    if (child(stbl, "stco", &stco)) { if (child(stbl, "co64", &stco)) return -1; co64 = 1; }
    if (stsd.n < 16) return -1;
    Span entries = { stsd.p + 8, stsd.n - 8 }, mp4a;
    *why = "not AAC-LC";
    if (child(entries, "mp4a", &mp4a)) return -1;
    if (asc(mp4a, s, why)) return -1;
    *why = "bad sample table";
    if (stsz.n < 12 || stsc.n < 8 || stco.n < 8) return -1;
    uint32_t fixed = be32(stsz.p + 4), count = be32(stsz.p + 8);
    if (!fixed && stsz.n < 12 + 4ull * count) return -1;
    uint32_t nsc = be32(stsc.p + 4), nco = be32(stco.p + 4);
    if (stsc.n < 8 + 12ull * nsc || stco.n < 8 + (co64 ? 8ull : 4ull) * nco) return -1;
    out->off = malloc(sizeof(uint64_t) * (count ? count : 1));
    out->size = malloc(sizeof(uint32_t) * (count ? count : 1));
    if (!out->off || !out->size) return -1;
    size_t k = 0;
    for (uint32_t c = 0; c < nco && k < count; c++) {
        uint32_t per = 0;
        for (uint32_t r = 0; r < nsc; r++)
            if (be32(stsc.p + 8 + 12 * r) <= c + 1) per = be32(stsc.p + 8 + 12 * r + 4);
        uint64_t o = co64 ? be64(stco.p + 8 + 8 * c) : be32(stco.p + 8 + 4 * c);
        for (uint32_t j = 0; j < per && k < count; j++, k++) {
            uint32_t sz = fixed ? fixed : be32(stsz.p + 12 + 4 * k);
            if (o + sz > file.n) return -1;
            out->off[k] = o;
            out->size[k] = sz;
            o += sz;
        }
    }
    if (k != count) return -1;
    out->n = count;
    return 0;
}

/* ---------------------------------------------------------------- loudness: BS.1770 gating over the frames */

static double integrated(const double *ms, size_t n, double rate) {
    if (!n) return NAN;
    double fdur = 1024.0 / rate;
    size_t blk = (size_t)(0.4 / fdur + 0.5), step = (size_t)(0.1 / fdur + 0.5);
    if (blk < 1) blk = 1;
    if (step < 1) step = 1;
    if (n < blk) blk = n;
    size_t nb = (n - blk) / step + 1;
    double *z = malloc(sizeof(double) * nb), sum = 0;
    if (!z) return NAN;
    for (size_t i = 0; i < blk; i++) sum += ms[i];
    for (size_t b = 0; b < nb; b++) {   // a running sum, recomputed now and then (rounding)
        if (b) {
            if (b % 256 == 0) { sum = 0; for (size_t i = 0; i < blk; i++) sum += ms[b * step + i]; }
            else for (size_t i = 0; i < step; i++) sum += ms[(b - 1) * step + blk + i] - ms[(b - 1) * step + i];
        }
        z[b] = sum / blk;
    }
    double abs_t = pow(10.0, (-70.0 + 0.691) / 10.0), acc = 0;
    size_t cnt = 0;
    for (size_t b = 0; b < nb; b++) if (z[b] > abs_t) { acc += z[b]; cnt++; }
    if (!cnt) { free(z); return NAN; }
    double rel_t = acc / cnt * pow(10.0, -10.0 / 10.0);
    acc = 0; cnt = 0;
    for (size_t b = 0; b < nb; b++) if (z[b] > abs_t && z[b] > rel_t) { acc += z[b]; cnt++; }
    free(z);
    return cnt ? -0.691 + 10 * log10(acc / cnt) : NAN;
}

// the dequantized spectrum's energy per frame -> mean square of 16-bit full-scale samples (calibrated, see top)
#define CAL (1.0 / (1024.0 * 2048.0 * 32768.0 * 32768.0))

/* ---------------------------------------------------------------- main */

static Stream st;

int main(int argc, char **argv) {
    int measure = 0, gain = 0, have_gain = 0;
    const char *file = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--measure")) measure = 1;
        else if (!strcmp(argv[i], "--gain") && i + 1 < argc) {
            char *e;
            long v = strtol(argv[++i], &e, 10);
            if (*e || v < -60 || v > 60) { fprintf(stderr, "mtgain: --gain -60..60\n"); return 2; }
            gain = (int)v;
            have_gain = 1;
        } else if (argv[i][0] != '-' && !file) file = argv[i];
        else { fprintf(stderr, "usage: mtgain [--measure] [--gain N] FILE\n"); return 2; }
    }
    if (!file || (!measure && !have_gain)) { fprintf(stderr, "usage: mtgain [--measure] [--gain N] FILE\n"); return 2; }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int fd = open(file, gain ? O_RDWR : O_RDONLY);
    struct stat sb;
    if (fd < 0 || fstat(fd, &sb) || sb.st_size < 16) { fprintf(stderr, "mtgain: %s: %s\n", file, strerror(errno ? errno : EINVAL)); return 1; }
    uint8_t *m = mmap(NULL, (size_t)sb.st_size, gain ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { fprintf(stderr, "mtgain: mmap: %s\n", strerror(errno)); return 1; }
    if (vlc_init()) { fprintf(stderr, "mtgain: bad tables\n"); return 1; }
    Span whole = { m, (size_t)sb.st_size };
    Samples sm = { 0, 0, 0 };
    const char *why = NULL;
    if (samples(whole, &st, &sm, &why)) {
        printf("{\"frames\":0,\"bad\":0,\"lkfs\":null,\"gain\":0,\"changed\":0,\"clamped\":0,\"silent\":0,\"error\":\"%s\"}\n", why);
        return 3;
    }
    // the first frames first: SBR (HE-AAC: its envelope would not move with global_gain) shows in every frame's
    // fill elements, and a stream these cannot read is left alone
    const char *err = NULL;
    Frame f;
    size_t probe = sm.n < 64 ? sm.n : 64, pbad = 0, psbr = 0;
    for (size_t i = 0; i < probe; i++) {
        if (frame(&st, m + sm.off[i], sm.size[i], &f)) pbad++;
        else if (f.sbr) psbr++;
    }
    if (psbr && psbr * 2 >= probe - pbad) err = "SBR";   // (HE-AAC has it in every frame; a stray one is noise)
    else if (pbad * 8 > probe) err = "unreadable frames";
    // the loudness: every frame read once more, with its spectrum
    size_t bad = 0, nms = 0;
    double lkfs = NAN;
    if (measure && !err) {
        st.measure = 1;
        k_weights(&st);
        double *ms = malloc(sizeof(double) * (sm.n ? sm.n : 1));
        if (!ms) return 1;
        for (size_t i = 0; i < sm.n; i++) {
            if (frame(&st, m + sm.off[i], sm.size[i], &f)) { bad++; continue; }
            ms[nms++] = f.energy * CAL;
        }
        lkfs = integrated(ms, nms, aac_rates[st.sfi]);
        free(ms);
        st.measure = 0;
    }
    // the gain: one pass, each readable frame as it is read (an unreadable one stays as it was)
    size_t changed = 0, clamped = 0, silent = 0;
    if (gain && !err) {
        bad = 0;
        for (size_t i = 0; i < sm.n; i++) {
            uint8_t *p = m + sm.off[i];
            if (frame(&st, p, sm.size[i], &f) || f.n > MAX_CH) { bad++; continue; }
            if (!f.n) { silent++; continue; }
            int d = gain < f.lo ? f.lo : gain > f.hi ? f.hi : gain;
            if (d != gain) clamped++;
            if (!d) continue;
            for (int k = 0; k < f.n; k++) put8(p, f.gg_pos[k], f.gg[k] + d);
            changed++;
        }
        if (msync(m, (size_t)sb.st_size, MS_SYNC)) { fprintf(stderr, "mtgain: msync: %s\n", strerror(errno)); return 1; }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long el = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    printf("{\"frames\":%zu,\"bad\":%zu,\"lkfs\":", sm.n, bad);
    if (isnan(lkfs) || err) printf("null"); else printf("%.2f", lkfs);
    printf(",\"gain\":%d,\"changed\":%zu,\"clamped\":%zu,\"silent\":%zu,\"rate\":%u,\"channels\":%d,\"ms\":%ld", err ? 0 : gain,
           changed, clamped, silent, aac_rates[st.sfi], st.channels, el);
    if (err) printf(",\"error\":\"%s\"", err);
    printf("}\n");
    return err ? 3 : 0;
}
