// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

// LvdouTtsProvider：绿豆 TTS 本地推理 + 芝麻 G2P 封装。
//
// 文件后大半部分是内嵌（vendored）的两个单文件引擎（保留上游原注释与结构，便于对照）：
//   绿豆 TTS   https://github.com/di404/lvdou-tts  src/lvdou.cpp
//   芝麻 G2P   https://github.com/di404/zhima-tts  src/zhima_g2p.cpp + zhima_pinyin_table.h
// 已去掉上游的 WASM 导出分支（LV_WASM / AWA_WASM）与 CLI main，只保留原生推理函数。
// 模型在 settings.json 的 tts_providers.lvdou.model_dir（.lvd 语音模型 + .zg2u 拼音模型）。
// 注意：两个上游仓库当前没有 LICENSE 文件，商用/分发前需确认授权。

#include "providers/tts/lvdou_tts_provider.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <system_error>
#include <utility>
#include <vector>

#include "common/log_wrapper.h"
#include "common/time_wrapper.h"

// ══════════════════════════════════════════════════════════════════════
// vendored: 绿豆 TTS 推理引擎 —— di404/lvdou-tts  src/lvdou.cpp（单文件，无第三方依赖）
// ══════════════════════════════════════════════════════════════════════
// 绿豆 TTS 推理引擎：拼音 -> 24 kHz 波形。单文件，无第三方依赖。
// 结构与 lvdou/model.py、lvdou/dsp.py 一一对应，数值由 scripts/parity.py 核对。
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static constexpr int SR = 24000, HOP = 256, SUB = 128, WIN = 512, N = 1024, BINS = N / 2 + 1;
static constexpr int VOCAB = 67, NBRK = 6, NTONE = 6;
static constexpr double PI = 3.14159265358979323846;
enum { ID_BOS = 1, ID_EOS = 2, ID_PAU = 5, ID_Q = 6, ID_EX = 7 };

// ---- 内存：合成过程中的缓冲统一登记，结束时一次释放 ----
struct Arena {
    void* p[256]; int n = 0;
    template <class T> T* get(size_t c) {
        T* q = (T*)std::malloc(c * sizeof(T) + 16);
        if (!q || n == 256) return nullptr;
        std::memset((void*)q, 0, c * sizeof(T) + 16);
        p[n++] = q; return q;
    }
    ~Arena() { while (n) std::free(p[--n]); }
};

// ---- 自适应二进制算术解码 ----
struct Bit { uint16_t p = 32768, n = 0; };
struct Dec {
    const uint8_t *b, *e; uint32_t range = 0xFFFFFFFFu, code = 0;
    Dec(const uint8_t* s, const uint8_t* t) : b(s), e(t) { for (int i = 0; i < 4; i++) code = code << 8 | next(); }
    uint32_t next() { return b < e ? *b++ : 0; }
    int bit(uint32_t p0) {
        uint32_t bound = (range >> 16) * p0; int r;
        if (code < bound) { range = bound; r = 0; } else { code -= bound; range -= bound; r = 1; }
        while (range < (1u << 24)) { range <<= 8; code = code << 8 | next(); }
        return r;
    }
    int bit(Bit& c) {
        int r = bit((uint32_t)c.p);
        int p = c.p, d = c.n + 2;
        p += r ? -(p / d) : (65536 - p) / d;
        c.p = (uint16_t)(p < 64 ? 64 : p > 65472 ? 65472 : p);
        if (c.n < 254) c.n++;
        return r;
    }
};
struct IntCoder {  // 小范围整数用一元码，大范围用自适应位长加原始尾数
    Bit z, s, u[16];
    int get(Dec& d, int q) {
        if (!d.bit(z)) return 0;
        int neg = d.bit(s), m = 1;
        if (q <= 15) { while (m < q && d.bit(u[m])) m++; }
        else {
            int k = 0; while (k < 8 && d.bit(u[k])) k++;
            for (int i = 0; i < k; i++) m = m << 1 | d.bit(32768u);
        }
        return neg ? -m : m;
    }
};

struct Block { float *dw, *w1, *w2, *g, *b, *b1; };
struct Model {
    int d, h, enc, pit, dec, dp, kh, kn, kp, ke, kd, bits;
    float *e_ph, *e_tone, *e_brk, *e_prev, *dur_w, *dur_b, *p_in, *p_pos, *p_out, *p_b, *d_pos, *out, *out_b, *phase, *nmod;
    Block blk[32];
};

static float* tensor(Dec& dc, int rows, int cols, int bits) {
    float* w = (float*)std::malloc((size_t)rows * cols * 4 + 16);
    if (!w) return nullptr;
    IntCoder ci, cs; int q = (1 << (bits - 1)) - 1, e = -40;
    for (int r = 0; r < rows; r++) {
        e += cs.get(dc, 255);
        float st = (float)std::exp((double)e * 0.125 * 0.6931471805599453);
        for (int c = 0; c < cols; c++) w[r * cols + c] = st * (float)ci.get(dc, q);
    }
    return w;
}
static bool load(Model& M, const uint8_t* b, int len) {
    if (len < 24 || std::memcmp(b, "LVD2", 4)) return false;
    int* f = &M.d; for (int i = 0; i < 12; i++) f[i] = b[4 + i];
    int nb = M.enc + M.pit + M.dec, B = M.bits;
    if (nb > 32 || !M.d || !M.h) return false;
    auto mx = [&](int x) { return x > B ? x : B; };
    Dec dc(b + 16, b + len); int d = M.d, dp = M.dp, K = M.kh + M.kn + M.kp;
    M.e_ph = tensor(dc, VOCAB, d, mx(5)); M.e_tone = tensor(dc, NTONE, d, mx(6));
    M.e_brk = tensor(dc, NBRK, d, mx(6)); M.e_prev = tensor(dc, NBRK, d, mx(6));
    M.dur_w = tensor(dc, 1, d, mx(8)); M.dur_b = tensor(dc, 1, 1, 8);
    M.p_in = tensor(dc, dp, d, B); M.p_pos = tensor(dc, dp, 4, mx(6));
    M.p_out = tensor(dc, 1, dp, mx(8)); M.p_b = tensor(dc, 1, 1, 8);
    M.d_pos = tensor(dc, d, 5, mx(6)); M.out = tensor(dc, K, d, mx(6)); M.out_b = tensor(dc, 1, K, 8);
    for (int i = 0; i < nb; i++) {
        bool p = i >= M.enc && i < M.enc + M.pit;
        int D = p ? dp : d, H = p ? 2 * dp : M.h, k = i < M.enc ? M.ke : M.kd;
        M.blk[i] = { tensor(dc, D, k, mx(5)), tensor(dc, H, D, B), tensor(dc, D, H, B), tensor(dc, 1, D, 8), tensor(dc, 1, D, 8), tensor(dc, 1, H, 8) };
    }
    M.phase = tensor(dc, 1, 16, 8); M.nmod = tensor(dc, 1, 2, 8);
    return M.nmod != nullptr;
}

// ---- 网络 ----
static inline float dot(const float* a, const float* b, int n) {
    float s0 = 0, s1 = 0, s2 = 0, s3 = 0; int i = 0;
    for (; i + 4 <= n; i += 4) { s0 += a[i] * b[i]; s1 += a[i + 1] * b[i + 1]; s2 += a[i + 2] * b[i + 2]; s3 += a[i + 3] * b[i + 3]; }
    for (; i < n; i++) s0 += a[i] * b[i];
    return s0 + s1 + s2 + s3;
}
static void run_block(const Block& B, float* x, int T, int d, int h, int k, int dil, float* tmp, float* hid) {
    for (int t = 0; t < T; t++) {
        float* y = tmp + t * d; double e = 0;
        for (int c = 0; c < d; c++) y[c] = 0;
        for (int j = 0; j < k; j++) {
            int s = t + (j - k / 2) * dil; if (s < 0 || s >= T) continue;
            const float* xs = x + s * d;
            for (int c = 0; c < d; c++) y[c] += B.dw[c * k + j] * xs[c];
        }
        for (int c = 0; c < d; c++) e += (double)y[c] * y[c];
        float n = (float)(1.0 / std::sqrt(e / d + 1e-5));
        for (int c = 0; c < d; c++) y[c] = y[c] * n * B.g[c] + B.b[c];
    }
    for (int t = 0; t < T; t++) {
        const float* y = tmp + t * d; float* xo = x + t * d;
        for (int i = 0; i < h; i++) { float v = dot(B.w1 + i * d, y, d) + B.b1[i]; hid[i] = v > 0 ? v : 0; }
        for (int c = 0; c < d; c++) xo[c] += dot(B.w2 + c * h, hid, h);
    }
}

// ---- FFT（复数基 2，长度 1024）----
struct FFT {
    float c[N / 2], s[N / 2]; uint16_t rev[N];
    void init() {
        for (int i = 0; i < N / 2; i++) { c[i] = (float)std::cos(2 * PI * i / N); s[i] = (float)-std::sin(2 * PI * i / N); }
        for (int i = 0; i < N; i++) { int r = 0; for (int b = 0; b < 10; b++) r |= ((i >> b) & 1) << (9 - b); rev[i] = (uint16_t)r; }
    }
    void run(float* re, float* im) const {
        for (int i = 0; i < N; i++) { int j = rev[i]; if (j > i) { float a = re[i]; re[i] = re[j]; re[j] = a; a = im[i]; im[i] = im[j]; im[j] = a; } }
        for (int L = 1, st = N / 2; L < N; L <<= 1, st >>= 1)
            for (int i = 0; i < N; i += 2 * L)
                for (int k = 0; k < L; k++) {
                    float wr = c[k * st], wi = s[k * st]; int a = i + k, b = a + L;
                    float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - xr; im[b] = im[a] - xi; re[a] += xr; im[a] += xi;
                }
    }
};

struct Rng {
    uint32_t x = 0x9E3779B9u; float spare = 0; bool has = false;
    double u() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return (x + 0.5) / 4294967296.0; }
    float gauss() {
        if (has) { has = false; return spare; }
        double r = std::sqrt(-2.0 * std::log(u())), a = 2 * PI * u();
        spare = (float)(r * std::sin(a)); has = true; return (float)(r * std::cos(a));
    }
};

static void interp_table(int k, int* idx, float* w) {
    double top = 2595 * std::log10(1 + SR / 2 / 700.0); int i = 1;
    auto hz = [&](int j) { return 700 * (std::pow(10.0, top * j / (k - 1) / 2595) - 1); };
    for (int b = 0; b < BINS; b++) {
        double f = (double)b * SR / N;
        while (i < k - 1 && hz(i) <= f) i++;
        double a = (f - hz(i - 1)) / (hz(i) - hz(i - 1));
        idx[b] = i - 1; w[b] = (float)(a < 0 ? 0 : a > 1 ? 1 : a);
    }
}

// 把频谱包络沿频率拉伸：a > 1 相当于声道变短。
static void warp(float* x, float a, float* tmp) {
    for (int k = 0; k < BINS; k++) {
        float p = k / a; if (p > BINS - 1.001f) p = BINS - 1.001f;
        int i = (int)p; float w = p - i; tmp[k] = x[i] * (1 - w) + x[i + 1] * w;
    }
    std::memcpy(x, tmp, BINS * sizeof(float));
}
// 声带和气流两路声音分别写进 out_h、out_n。tract 是每帧的声道长度系数，可以为空。
static void vocode(const Model& M, const float* lf0, const float* env, int T, const float* ext_noise, const float* tract, float* out_h, float* out_n, uint32_t seed = 0x9E3779B9u) {
    Arena A; int n = T * HOP, K = M.kh + M.kn + M.kp;
    float *pul = A.get<float>(n + WIN), *noi = A.get<float>(n + WIN), *lg = A.get<float>(BINS * 2), *f0 = A.get<float>(T + 1);
    FFT* F = A.get<FFT>(1); F->init(); Rng rng; rng.x = seed;
    for (int t = 0; t < T; t++) f0[t] = 220.0f * std::exp(lf0[t]);
    f0[T] = f0[T - 1];
    double depth = 0.9 / (1 + std::exp(-(double)M.nmod[0])), off = M.nmod[1], ph0 = 0;
    for (int t = 0; t < T; t++) {
        double a = f0[t], df = f0[t + 1] - a;
        for (int i = 0; i < HOP; i++) {
            double ph = ph0 + (a * i + df * i * (i - 1) / (2 * HOP)) / SR; ph -= std::floor(ph);
            double h = 0.48 * SR / (a + df * i / HOP), nh = std::floor(h), d = ph > 0.5 ? ph - 1 : ph, s = 2 * std::sin(PI * d);
            double dk = std::fabs(s) < 1e-4 ? nh : std::sin(2 * PI * (nh + 0.5) * d) / s - 0.5;
            int j = t * HOP + i;
            pul[j] = (float)((dk + (h - nh) * std::cos(2 * PI * (nh + 1) * d)) * std::sqrt(2 / h));
            noi[j] = (float)((ext_noise ? ext_noise[j] : rng.gauss()) * (1 + depth * std::cos(2 * PI * ph + off)));
        }
        ph0 += (a * HOP + df * (HOP - 1) / 2.0) / SR; ph0 -= std::floor(ph0);
    }
    int *ih = A.get<int>(BINS), *in = A.get<int>(BINS);
    float *wh = A.get<float>(BINS), *wn = A.get<float>(BINS), *gp = A.get<float>(BINS), *ex = A.get<float>(BINS), *win = A.get<float>(WIN);
    float *re = A.get<float>(N), *im = A.get<float>(N), *xr = A.get<float>(N), *xi = A.get<float>(N), *yr = A.get<float>(N), *yi = A.get<float>(N), *fr = A.get<float>(K), *sf = A.get<float>(M.kp * BINS + 1);
    interp_table(M.kh, ih, wh); interp_table(M.kn, in, wn);
    for (int b = 0; b < BINS; b++) { double s = 0; for (int q = 1; q <= 16; q++) s += M.phase[q - 1] * std::sin(q * PI * b / (N / 2)) / (1 + q / 4.0); gp[b] = (float)s; }
    for (int q = 1; q <= M.kp; q++) for (int b = 0; b < BINS; b++) sf[(q - 1) * BINS + b] = (float)(std::sin(q * PI * b / (N / 2)) / (1 + q / 4.0));
    for (int i = 0; i < WIN; i++) win[i] = (float)(0.25 - 0.25 * std::cos(2 * PI * i / WIN));
    for (int i = 0; i < n; i++) out_h[i] = out_n[i] = 0;
    for (int m = 0; m <= 2 * T; m++) {
        int i0 = m ? (m - 1) >> 1 : -1; float w = m & 1 ? 0.0f : 0.5f;
        int a = i0 < 0 ? 0 : i0 > T - 1 ? T - 1 : i0, b = i0 + 1 > T - 1 ? T - 1 : i0 + 1;
        for (int k = 0; k < K; k++) fr[k] = env[a * K + k] * (1 - w) + env[b * K + k] * w;
        float *lh = lg, *ln = lg + BINS;
        for (int k = 0; k < BINS; k++) {
            lh[k] = fr[ih[k]] * (1 - wh[k]) + fr[ih[k] + 1] * wh[k];
            ln[k] = fr[M.kh + in[k]] * (1 - wn[k]) + fr[M.kh + in[k] + 1] * wn[k];
        }
        if (tract) {
            float al = tract[a] * (1 - w) + tract[b] * w;
            if (al != 1.0f) { warp(lh, al, ex); warp(ln, al, ex); }
        }
        const float* fp = fr + M.kh + M.kn;
        for (int k = 0; k < BINS; k++) ex[k] = gp[k];
        for (int q = 0; q < M.kp; q++) for (int k = 0; k < BINS; k++) ex[k] += fp[q] * sf[q * BINS + k];
        // 两个实偶谱合并成一次复数变换，求倒谱后折叠成最小相位
        for (int k = 0; k < N; k++) { int q = k < BINS ? k : N - k; re[k] = lh[q] / N; im[k] = ln[q] / N; }
        F->run(re, im);
        for (int k = 1; k < N / 2; k++) { re[k] *= 2; im[k] *= 2; re[N - k] = 0; im[N - k] = 0; }
        F->run(re, im);
        for (int i = 0; i < N; i++) {
            int j = m * SUB - 2 * SUB + i; bool in_ = i < WIN && j >= 0 && j < n;
            xr[i] = in_ ? pul[j] * win[i] : 0; xi[i] = in_ ? noi[j] * win[i] : 0;
        }
        F->run(xr, xi);
        for (int k = 0; k < BINS; k++) {
            int q = (N - k) & (N - 1);
            // re/im 是两个实序列的合并谱：各自的虚部就是相位
            float ph = 0.5f * (im[k] - im[q]) + ex[k], pn = -0.5f * (re[k] - re[q]);
            float ar = 0.5f * (xr[k] + xr[q]), ai = 0.5f * (xi[k] - xi[q]), br = 0.5f * (xi[k] + xi[q]), bi = -0.5f * (xr[k] - xr[q]);
            auto cl = [](float v) { return v < -14 ? -14.0f : v > 6 ? 6.0f : v; };
            float gh = std::exp(cl(lh[k])), gn = std::exp(cl(ln[k]));
            float hr = gh * std::cos(ph), hi = gh * std::sin(ph), nr = gn * std::cos(pn), ni = gn * std::sin(pn);
            float Hr = ar * hr - ai * hi, Hi = ar * hi + ai * hr, Nr = br * nr - bi * ni, Ni = br * ni + bi * nr;
            if (k == 0 || k == N / 2) Hi = Ni = 0;
            // 两个实信号合并成 h + i·n 做一次逆变换；写成共轭后用正变换计算，结果是 h - i·n
            yr[k] = (Hr - Ni) / N; yi[k] = -(Hi + Nr) / N;
            if (k && k < N / 2) { yr[N - k] = (Hr + Ni) / N; yi[N - k] = (Hi - Nr) / N; }
        }
        F->run(yr, yi);
        for (int i = 0; i < N; i++) { int j = m * SUB - 2 * SUB + i; if (j >= 0 && j < n) { out_h[j] += yr[i]; out_n[j] -= yi[i]; } }
    }
}

// ---- 拼音解析，规则与 lvdou/frontend.py 相同 ----
static const char* const SYMS[VOCAB] = {
    "<pad>", "<bos>", "<eos>", "<sp>", "<unk>", "_", "?", "!", "b", "p", "m", "f", "d", "t", "n", "l", "g", "k", "h", "j", "q", "x",
    "zh", "ch", "sh", "r", "z", "c", "s", "a", "o", "e", "i", "u", "v", "er", "ix", "iy", "ai", "ei", "ao", "ou", "ia", "ie", "ua", "uo", "ve",
    "iao", "iou", "uai", "uei", "an", "en", "in", "vn", "ian", "uan", "van", "uen", "ang", "eng", "ing", "ong", "iang", "uang", "iong", "ueng" };
static const char* const ZERO[][2] = {
    {"yi", "i"}, {"yin", "in"}, {"ying", "ing"}, {"ya", "ia"}, {"yo", "uo"}, {"ye", "ie"}, {"yai", "ai"}, {"yao", "iao"}, {"you", "iou"}, {"yan", "ian"},
    {"yang", "iang"}, {"yong", "iong"}, {"wu", "u"}, {"wa", "ua"}, {"wo", "uo"}, {"wai", "uai"}, {"wei", "uei"}, {"wan", "uan"}, {"wen", "uen"},
    {"wang", "uang"}, {"weng", "ueng"}, {"yu", "v"}, {"yue", "ve"}, {"yuan", "van"}, {"yun", "vn"}, {"ng", "eng"}, {"hng", "eng"}, {"m", "en"}, {"n", "en"}, {"hm", "en"} };
static const char* const NORM[][2] = { {"iu", "iou"}, {"ui", "uei"}, {"un", "uen"}, {"ue", "ve"}, {"io", "uo"}, {"ng", "eng"}, {"m", "en"}, {"n", "en"} };
static bool eq(const char* a, const char* b) { return !std::strcmp(a, b); }
static int sym(const char* s, int lo) { for (int i = lo; i < VOCAB; i++) if (eq(SYMS[i], s)) return i; return -1; }
static bool split(const char* s, int& ini, int& fin) {
    ini = -1;
    for (auto& z : ZERO) if (eq(s, z[0])) { fin = sym(z[1], 29); return true; }
    const char* f = s;
    for (int pass = 2; pass && ini < 0; pass--)
        for (int i = 8; i < 29; i++) { int n = (int)std::strlen(SYMS[i]); if (n == pass && (int)std::strlen(s) > n && !std::memcmp(s, SYMS[i], n)) { ini = i; f = s + n; break; } }
    char c = ini >= 0 ? SYMS[ini][0] : 0; bool jqx = c == 'j' || c == 'q' || c == 'x', h2 = ini >= 0 && SYMS[ini][1];
    if (jqx && f[0] == 'u') { if (eq(f, "u")) f = "v"; else if (eq(f, "ue")) f = "ve"; else if (eq(f, "uan")) f = "van"; else if (eq(f, "un")) f = "vn"; }
    if (eq(f, "i") && (h2 || c == 'r')) f = "iy";
    else if (eq(f, "i") && (c == 'z' || c == 'c' || c == 's')) f = "ix";
    else for (auto& z : NORM) if (eq(f, z[0])) { f = z[1]; break; }
    fin = sym(f, 29); return fin >= 0;
}
static int parse(const char* s, int* ids, int* tones, int* brk) {
    int n = 0, start = 0, endp = 0;
    auto push = [&](int i, int t, int b) { ids[n] = i; tones[n] = t; brk[n++] = b; };
    push(ID_BOS, 0, 5);
    while (*s) {
        char c = *s;
        if (c == '_' || c == '?' || c == '!' || c == ',' || c == '.' || c == ';') {
            endp = c == '?' ? ID_Q : c == '!' ? ID_EX : 0; s++;
            if (ids[n - 1] != ID_BOS && ids[n - 1] != ID_PAU) { for (int i = start; i < n; i++) brk[i] = 3; push(ID_PAU, 0, 3); }
            continue;
        }
        char b[12]; int k = 0;
        for (;; s++) {
            c = *s; if (c >= 'A' && c <= 'Z') c += 32;
            if ((uint8_t)c == 0xC3 && ((uint8_t)s[1] == 0xBC || (uint8_t)s[1] == 0x9C)) { s++; c = 'v'; }
            if (c == ':' && k && b[k - 1] == 'u') { b[k - 1] = 'v'; continue; }
            if (c < 'a' || c > 'z') break;
            if (k < 11) b[k++] = c;
        }
        b[k] = 0; if (!k) { s++; continue; }
        int tone = *s >= '1' && *s <= '5' ? *s++ - '0' : 5, ini, fin;
        bool er = k > 2 && b[k - 1] == 'r'; if (er) b[k - 1] = 0;
        if (!split(b, ini, fin)) continue;
        endp = 0; start = n;
        if (ini >= 0) push(ini, tone, 5);
        push(fin, tone, 5); if (er) push(35, 5, 5);
    }
    if (n < 2) return 0;
    if (ids[n - 1] == ID_PAU) n--;
    for (int i = start; i < n; i++) brk[i] = 4;
    if (endp) push(endp, 0, 4);
    push(ID_EOS, 0, 4);
    return n;
}

// 合成分三步，每一步的结果都可以在下一步之前修改：
// plan 决定读音和每个音素的时长，pitch 决定每帧音高，render 决定音色并生成波形。
struct Job {
    int L = 0, T = 0, *ids = nullptr, *tones = nullptr, *dur = nullptr, *ix = nullptr;
    float *x = nullptr, *len = nullptr, *pos = nullptr;
    float *lf0 = nullptr;  // 实际发声的音高，单位是相对 220 Hz 的自然对数
    float *net = nullptr;  // 音色网络看到的音高。变声时保持原样，音色才不会超出训练范围
    float *tract = nullptr, *env = nullptr, *h = nullptr, *n = nullptr;
};
static bool plan(const Model& M, Job& J, Arena& A, const char* text) {
    int cap = (int)std::strlen(text) * 3 + 8, d = M.d;
    J.ids = A.get<int>(cap); J.tones = A.get<int>(cap); int* brk = A.get<int>(cap);
    if (!brk) return false;
    int L = J.L = parse(text, J.ids, J.tones, brk); if (!L) return false;
    float *x = J.x = A.get<float>(L * d), *hid = A.get<float>(M.h), *tmp = A.get<float>(L * d);
    J.len = A.get<float>(L); J.dur = A.get<int>(L); if (!J.dur) return false;
    for (int i = 0; i < L; i++) {
        const float *a = M.e_ph + J.ids[i] * d, *b = M.e_tone + J.tones[i] * d, *c = M.e_brk + brk[i] * d, *p = M.e_prev + (i ? brk[i - 1] : 4) * d;
        for (int k = 0; k < d; k++) x[i * d + k] = a[k] + b[k] + c[k] + p[k];
    }
    for (int l = 0; l < M.enc; l++) run_block(M.blk[l], x, L, d, M.h, M.ke, 1 + l % 3, tmp, hid);
    for (int i = 0; i < L; i++) J.len[i] = std::expm1(dot(M.dur_w, x + i * d, d) + M.dur_b[0]);
    return true;
}
// 用 plan 算出的长度除以语速，取整成帧数
static void set_speed(Job& J, float speed) {
    double acc = 0; int last = 0;
    for (int i = 0; i < J.L; i++) {
        double v = (double)J.len[i] / speed; acc += v < 1 ? 1 : v;
        int e = (int)std::floor(acc + 0.5); J.dur[i] = e - last; last = e;
    }
}
static bool pitch(const Model& M, Job& J, Arena& A) {
    int d = M.d, dp = M.dp, T = 0;
    for (int i = 0; i < J.L; i++) { if (J.dur[i] < 1) J.dur[i] = 1; T += J.dur[i]; }
    J.T = T; int* ix = J.ix = A.get<int>(T); float* pos = J.pos = A.get<float>(T * 5);
    float *u = A.get<float>(T * dp), *tm = A.get<float>(T * dp), *hid = A.get<float>(2 * dp);
    J.lf0 = A.get<float>(T); J.net = A.get<float>(T); J.tract = A.get<float>(T); if (!J.tract) return false;
    for (int i = 0, t = 0; i < J.L; i++)
        for (int o = 0; o < J.dur[i]; o++, t++) {
            int n = J.dur[i], e = o < n - 1 - o ? o : n - 1 - o; float r = (o + 0.5f) / n, *p = pos + t * 5;
            ix[t] = i; p[0] = r; p[1] = 1 - r; p[2] = std::log1p((float)n) * 0.25f; p[3] = (e > 8 ? 8 : e) / 8.0f;
        }
    for (int t = 0; t < T; t++) for (int k = 0; k < dp; k++) u[t * dp + k] = dot(M.p_in + k * d, J.x + ix[t] * d, d) + dot(M.p_pos + k * 4, pos + t * 5, 4);
    for (int l = 0; l < M.pit; l++) run_block(M.blk[M.enc + l], u, T, dp, 2 * dp, M.kd, 1 << (l % 3), tm, hid);
    for (int t = 0; t < T; t++) { J.lf0[t] = J.net[t] = dot(M.p_out, u + t * dp, dp) + M.p_b[0]; J.tract[t] = 1; }
    return true;
}
static bool render(const Model& M, Job& J, Arena& A, const float* noise, uint32_t seed) {
    int d = M.d, T = J.T, K = M.kh + M.kn + M.kp;
    float *y = A.get<float>(T * d), *tm = A.get<float>(T * d), *hid = A.get<float>(M.h);
    J.env = A.get<float>(T * K); J.h = A.get<float>(T * HOP); J.n = A.get<float>(T * HOP); if (!J.n) return false;
    for (int t = 0; t < T; t++) J.pos[t * 5 + 4] = J.net[t] * 2;
    for (int t = 0; t < T; t++) for (int k = 0; k < d; k++) y[t * d + k] = J.x[J.ix[t] * d + k] + dot(M.d_pos + k * 5, J.pos + t * 5, 5);
    for (int l = 0; l < M.dec; l++) run_block(M.blk[M.enc + M.pit + l], y, T, d, M.h, M.kd, 1 << (l % 3), tm, hid);
    for (int t = 0; t < T; t++) for (int k = 0; k < K; k++) J.env[t * K + k] = dot(M.out + k * d, y + t * d, d) + M.out_b[k];
    vocode(M, J.lf0, J.env, T, noise, J.tract, J.h, J.n, seed); return true;
}


// ══════════════════════════════════════════════════════════════════════
// vendored: 芝麻 G2P —— di404/zhima-tts  src/zhima_g2p.cpp + src/zhima_pinyin_table.h
// ══════════════════════════════════════════════════════════════════════
// Zhima-G2P Ultra-Tiny Standalone Mandarin Chinese Hanzi G2P Engine (Zero-STL C++20, ZG2U format)
// Exports for WASM: wasm_alloc, wasm_mark, wasm_reset, wasm_reset_all, g2p_load, g2p_convert, g2p_out_ptr
// CLI usage: ./zhima-g2p <model.zg2u> <chinese_text>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// ---- vendored: zhima_pinyin_table.h ----
// Auto-generated canonical Mandarin toneless pinyin table (shared with train/zh_pinyin_table.py)

static constexpr int N_PY = 419;
static const char* const PINYIN_TABLE[N_PY] = {
    "a", "ai", "an", "ang", "ao", "ba", "bai", "ban", "bang", "bao",
    "bei", "ben", "beng", "bi", "bian", "biao", "bie", "bin", "bing", "bo",
    "bu", "ca", "cai", "can", "cang", "cao", "ce", "cen", "ceng", "cha",
    "chai", "chan", "chang", "chao", "che", "chen", "cheng", "chi", "chong", "chou",
    "chu", "chua", "chuai", "chuan", "chuang", "chui", "chun", "chuo", "ci", "cong",
    "cou", "cu", "cuan", "cui", "cun", "cuo", "da", "dai", "dan", "dang",
    "dao", "de", "dei", "den", "deng", "di", "dia", "dian", "diao", "die",
    "ding", "diu", "dong", "dou", "du", "duan", "dui", "dun", "duo", "e",
    "ei", "en", "eng", "er", "fa", "fan", "fang", "fei", "fen", "feng",
    "fiao", "fo", "fou", "fu", "ga", "gai", "gan", "gang", "gao", "ge",
    "gei", "gen", "geng", "gong", "gou", "gu", "gua", "guai", "guan", "guang",
    "gui", "gun", "guo", "ha", "hai", "han", "hang", "hao", "he", "hei",
    "hen", "heng", "hm", "hng", "hong", "hou", "hu", "hua", "huai", "huan",
    "huang", "hui", "hun", "huo", "ji", "jia", "jian", "jiang", "jiao", "jie",
    "jin", "jing", "jiong", "jiu", "ju", "juan", "jue", "jun", "ka", "kai",
    "kan", "kang", "kao", "ke", "kei", "ken", "keng", "kong", "kou", "ku",
    "kua", "kuai", "kuan", "kuang", "kui", "kun", "kuo", "la", "lai", "lan",
    "lang", "lao", "le", "lei", "len", "leng", "li", "lia", "lian", "liang",
    "liao", "lie", "lin", "ling", "liu", "lo", "long", "lou", "lu", "luan",
    "lun", "luo", "lv", "lve", "m", "ma", "mai", "man", "mang", "mao",
    "me", "mei", "men", "meng", "mi", "mian", "miao", "mie", "min", "ming",
    "miu", "mo", "mou", "mu", "n", "na", "nai", "nan", "nang", "nao",
    "ne", "nei", "nen", "neng", "ng", "ni", "nian", "niang", "niao", "nie",
    "nin", "ning", "niu", "nong", "nou", "nu", "nuan", "nun", "nuo", "nv",
    "nve", "o", "ou", "pa", "pai", "pan", "pang", "pao", "pei", "pen",
    "peng", "pi", "pian", "piao", "pie", "pin", "ping", "po", "pou", "pu",
    "qi", "qia", "qian", "qiang", "qiao", "qie", "qin", "qing", "qiong", "qiu",
    "qu", "quan", "que", "qun", "ran", "rang", "rao", "re", "ren", "reng",
    "ri", "rong", "rou", "ru", "rua", "ruan", "rui", "run", "ruo", "sa",
    "sai", "san", "sang", "sao", "se", "sen", "seng", "sha", "shai", "shan",
    "shang", "shao", "she", "shei", "shen", "sheng", "shi", "shou", "shu", "shua",
    "shuai", "shuan", "shuang", "shui", "shun", "shuo", "si", "song", "sou", "su",
    "suan", "sui", "sun", "suo", "ta", "tai", "tan", "tang", "tao", "te",
    "tei", "teng", "ti", "tian", "tiao", "tie", "ting", "tong", "tou", "tu",
    "tuan", "tui", "tun", "tuo", "wa", "wai", "wan", "wang", "wei", "wen",
    "weng", "wo", "wu", "xi", "xia", "xian", "xiang", "xiao", "xie", "xin",
    "xing", "xiong", "xiu", "xu", "xuan", "xue", "xun", "ya", "yan", "yang",
    "yao", "ye", "yi", "yin", "ying", "yo", "yong", "you", "yu", "yuan",
    "yue", "yun", "za", "zai", "zan", "zang", "zao", "ze", "zei", "zen",
    "zeng", "zha", "zhai", "zhan", "zhang", "zhao", "zhe", "zhei", "zhen", "zheng",
    "zhi", "zhong", "zhou", "zhu", "zhua", "zhuai", "zhuan", "zhuang", "zhui", "zhun",
    "zhuo", "zi", "zong", "zou", "zu", "zuan", "zui", "zun", "zuo",
};

static constexpr int CDF_TOT = 16384;
static constexpr int MAX_CANDS = 3;

template <typename T>
struct Vec {
    T* d = nullptr;
    int n = 0, cap = 0;
    ~Vec() { std::free(d); }
    void reserve(int c) {
        if (c > cap) {
            int nc = cap ? cap * 2 : 64;
            while (nc < c) nc *= 2;
            d = (T*)std::realloc(d, (size_t)nc * sizeof(T));
            cap = nc;
        }
    }
    void resize(int m) { reserve(m); if (m > n) std::memset((void*)(d + n), 0, (size_t)(m - n) * sizeof(T)); n = m; }
    void push(T v) { if (n == cap) reserve(n + 1); d[n++] = v; }
    T& operator[](int i) { return d[i]; }
    const T& operator[](int i) const { return d[i]; }
};

static void utf8_to_cp(const char* s, Vec<uint32_t>& out) {
    const uint8_t* p = (const uint8_t*)s;
    while (*p) {
        uint32_t c = *p;
        if (c < 0x80) { out.push(c); p++; }
        else if ((c & 0xE0) == 0xC0 && p[1]) { out.push(((c & 0x1F) << 6) | (p[1] & 0x3F)); p += 2; }
        else if ((c & 0xF0) == 0xE0 && p[1] && p[2]) { out.push(((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F)); p += 3; }
        else if ((c & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { out.push(((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F)); p += 4; }
        else p++;
    }
}

static bool is_hanzi(uint32_t c) { return c >= 0x4E00 && c <= 0x9FFF; }
static bool is_digit(uint32_t c) { return c >= '0' && c <= '9'; }
static bool is_alpha(uint32_t c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

static uint32_t ctx_hash16(uint64_t tag, uint32_t cp_p, uint32_t cp_c, uint32_t cp_n) {
    uint64_t h = tag * 0x9E3779B97F4A7C15ULL
               + ((uint64_t)cp_p + 1ULL) * 0xBF58476D1CE4E5B9ULL
               + ((uint64_t)cp_c + 1ULL) * 0x94D049BB133111EBULL
               + ((uint64_t)cp_n + 1ULL) * 0x517CC1B727220A95ULL;
    h ^= h >> 30;
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 27;
    h *= 0x94D049BB133111EBULL;
    h ^= h >> 31;
    return (uint32_t)(h & 0xFFFFu);
}

static uint16_t rd16(const uint8_t* p, int& at) {
    uint16_t v = (uint16_t)p[at] | ((uint16_t)p[at + 1] << 8);
    at += 2;
    return v;
}

static int bsearch_u32(const Vec<uint32_t>& arr, uint32_t key) {
    int l = 0, r = arr.n - 1;
    while (l <= r) {
        int m = (l + r) >> 1;
        uint32_t v = arr[m];
        if (v == key) return m;
        if (v < key) l = m + 1; else r = m - 1;
    }
    return -1;
}

struct BitReader {
    const uint8_t* d;
    int bi, nb;
    void init(const uint8_t* data, int nbytes) { d = data; bi = 0; nb = nbytes * 8; }
    int get_bit() {
        if (bi < nb) { int b = (d[bi >> 3] >> (7 - (bi & 7))) & 1; bi++; return b; }
        return 0;
    }
    uint32_t get_bits(int k) {
        uint32_t v = 0;
        for (int i = 0; i < k; i++) v = (v << 1) | (uint32_t)get_bit();
        return v;
    }
    void get_gr(int count, int k, uint32_t base, Vec<uint32_t>& out) {
        out.resize(count);
        uint32_t prev = base - 1u;
        for (int i = 0; i < count; i++) {
            uint32_t q = 0;
            while (get_bit() == 1) q++;
            uint32_t r = get_bits(k);
            prev += 1u + ((q << k) | r);
            out[i] = prev;
        }
    }
};

static void build_cdf_from_w(const double* w, int n, int64_t* cdf) {
    double tot = 0.0;
    for (int i = 0; i < n; i++) tot += w[i];
    int64_t csum = 0;
    int best = 0;
    Vec<int64_t> f; f.resize(n);
    for (int i = 0; i < n; i++) {
        double p = (tot > 0.0) ? (w[i] / tot) : (1.0 / (double)n);
        int64_t c = (int64_t)std::llround(p * (double)(CDF_TOT - n));
        if (c < 1) c = 1;
        f[i] = c; csum += c;
        if (c > f[best]) best = i;
    }
    f[best] += (int64_t)CDF_TOT - csum;
    if (f[best] < 1) {
        csum = 0; best = 0;
        for (int i = 0; i < n; i++) { if (f[i] < 1) f[i] = 1; csum += f[i]; if (f[i] > f[best]) best = i; }
        f[best] += (int64_t)CDF_TOT - csum;
    }
    cdf[0] = 0;
    for (int i = 0; i < n; i++) cdf[i + 1] = cdf[i] + f[i];
}

static void build_u8_cdf(const uint8_t* q, int n, int64_t* cdf) {
    double w[16];
    for (int i = 0; i < n; i++) { double v = (double)q[i]; w[i] = v * v; }
    build_cdf_from_w(w, n, cdf);
}

static void build_nibble_cdf(const uint8_t* q, int n, int64_t* cdf) {
    Vec<double> w; w.resize(n);
    for (int i = 0; i < n; i++) {
        uint8_t b = q[i >> 1];
        int v = (i & 1) ? ((b >> 4) & 0x0F) : (b & 0x0F);
        if (v < 1) v = 1;
        w[i] = std::pow((double)v, 2.2);
    }
    build_cdf_from_w(w.d, n, cdf);
}

struct ArithDec {
    const uint8_t* d;
    int bi, nb;
    int64_t lo, hi, val;
    int next_bit() {
        if (bi < nb) { int b = (d[bi >> 3] >> (7 - (bi & 7))) & 1; bi++; return b; }
        return 0;
    }
    void init(const uint8_t* data, int nbytes) {
        d = data; bi = 0; nb = nbytes * 8;
        lo = 0; hi = (1LL << 30) - 1; val = 0;
        for (int i = 0; i < 30; i++) val = (val << 1) | (int64_t)next_bit();
    }
    int decode(const int64_t* cdf, int n) {
        constexpr int64_t HALF = 1LL << 29, QTR = 1LL << 28;
        int64_t rng = hi - lo + 1;
        int64_t scaled = ((val - lo + 1) * CDF_TOT - 1) / rng;
        int l = 0, r = n - 1;
        while (l < r) {
            int m = (l + r + 1) >> 1;
            if (cdf[m] <= scaled) l = m; else r = m - 1;
        }
        hi = lo + (rng * cdf[l + 1]) / CDF_TOT - 1;
        lo = lo + (rng * cdf[l]) / CDF_TOT;
        for (;;) {
            if (hi < HALF) {
            } else if (lo >= HALF) {
                val -= HALF; lo -= HALF; hi -= HALF;
            } else if (lo >= QTR && hi < 3 * QTR) {
                val -= QTR; lo -= QTR; hi -= QTR;
            } else break;
            lo <<= 1; hi = (hi << 1) | 1;
            val = (val << 1) | (int64_t)next_bit();
        }
        return l;
    }
};

struct G2PModel {
    Vec<uint32_t> cps, ov2_keys, ov3_keys;
    Vec<uint8_t> ov3_vals, k_nc;
    Vec<int> k_off;
    Vec<uint16_t> k_py;
    Vec<uint8_t> k_tone;

    bool load_mem(const uint8_t* dp, int sz) {
        if (!dp || sz < 24 || std::memcmp(dp, "ZG2U", 4) != 0) return false;
        int at = 4;
        int n_k = rd16(dp, at);
        int n_ov2 = rd16(dp, at);
        int n_ov3 = rd16(dp, at);
        int n_gr = rd16(dp, at);
        int k_cp = dp[at++], k_ov2 = dp[at++], k_ov3 = dp[at++];

        const uint8_t* nc_q = dp + at; at += MAX_CANDS;
        const uint8_t* t_q = dp + at; at += 5;
        int py_nib_len = (N_PY + 1) >> 1;
        const uint8_t* py_q = dp + at; at += py_nib_len;
        const uint8_t* gr_p = dp + at; at += n_gr;
        if (at > sz) return false;

        BitReader br; br.init(gr_p, n_gr);
        br.get_gr(n_k, k_cp, 0x4E00u, cps);
        br.get_gr(n_ov2, k_ov2, 0u, ov2_keys);
        br.get_gr(n_ov3, k_ov3, 0u, ov3_keys);
        ov3_vals.resize(n_ov3);
        for (int i = 0; i < n_ov3; i++) ov3_vals[i] = (uint8_t)br.get_bits(2);

        int64_t nc_cdf[MAX_CANDS + 1], t_cdf[6];
        Vec<int64_t> py_cdf; py_cdf.resize(N_PY + 1);
        build_u8_cdf(nc_q, MAX_CANDS, nc_cdf);
        build_u8_cdf(t_q, 5, t_cdf);
        build_nibble_cdf(py_q, N_PY, py_cdf.d);

        ArithDec ad; ad.init(dp + at, sz - at);
        k_nc.resize(n_k); k_off.resize(n_k);
        int n_ent = 0;
        for (int i = 0; i < n_k; i++) {
            k_off[i] = n_ent;
            uint8_t nc = (uint8_t)(ad.decode(nc_cdf, MAX_CANDS) + 1);
            k_nc[i] = nc;
            n_ent += nc;
        }
        k_py.resize(n_ent); k_tone.resize(n_ent);
        for (int i = 0; i < n_ent; i++) k_py[i] = (uint16_t)ad.decode(py_cdf.d, N_PY);
        for (int i = 0; i < n_ent; i++) k_tone[i] = (uint8_t)(ad.decode(t_cdf, 5) + 1);
        return true;
    }

    bool load(const char* path) {
        FILE* fp = std::fopen(path, "rb");
        if (!fp) return false;
        std::fseek(fp, 0, SEEK_END); long sz = std::ftell(fp); std::fseek(fp, 0, SEEK_SET);
        Vec<uint8_t> d; d.resize((int)sz);
        if ((long)std::fread(d.d, 1, (size_t)sz, fp) != sz) { std::fclose(fp); return false; }
        std::fclose(fp);
        return load_mem(d.d, (int)sz);
    }
};

// ---------------- 0-byte Mandarin normalization helpers (numbers, %, decimals, ASCII acronyms) ----------------
struct Syl { const char* py; uint8_t tone; uint8_t sep; }; // sep: 0=none, 1='_', 2='?', 3='!'

static const char* const DIGIT_PY[10] = {"ling","yi","er","san","si","wu","liu","qi","ba","jiu"};
static const uint8_t DIGIT_T[10] = {2, 1, 4, 1, 4, 3, 4, 1, 1, 3};

static void emit_digit(int d, Vec<Syl>& out) {
    if (d >= 0 && d <= 9) out.push({DIGIT_PY[d], DIGIT_T[d], 0});
}

static void emit_int_mandarin(uint64_t n, Vec<Syl>& out) {
    if (n == 0) { emit_digit(0, out); return; }
    int num_start = out.n;
    auto emit_4 = [&](uint64_t v, bool lead_zero) {
        int seg_start = out.n;
        bool need_zero = lead_zero;
        const uint64_t units[4] = {1000, 100, 10, 1};
        const char* upy[4] = {"qian", "bai", "shi", ""};
        const uint8_t ut[4] = {1, 3, 2, 0};
        for (int i = 0; i < 4; i++) {
            uint64_t q = v / units[i]; v %= units[i];
            if (q > 0) {
                if (need_zero) { emit_digit(0, out); need_zero = false; }
                if (!(i == 2 && q == 1 && !lead_zero && out.n == num_start)) emit_digit((int)q, out);
                if (ut[i]) out.push({upy[i], ut[i], 0});
            } else {
                need_zero = (out.n > seg_start);
            }
        }
    };
    if (n >= 100000000ULL) {
        emit_4(n / 100000000ULL, false);
        out.push({"yi", 4, 0});
        n %= 100000000ULL;
        if (n > 0 && n < 10000000ULL) emit_digit(0, out);
    }
    if (n >= 10000ULL) {
        emit_4(n / 10000ULL, false);
        out.push({"wan", 4, 0});
        n %= 10000ULL;
        if (n > 0 && n < 1000ULL) emit_digit(0, out);
    }
    if (n > 0) {
        if (n >= 10 && n <= 19 && out.n == num_start) {
            out.push({"shi", 2, 0});
            if (n > 10) emit_digit((int)(n - 10), out);
        } else {
            emit_4(n, false);
        }
    }
}

static void emit_ascii_letter(char ch, Vec<Syl>& out) {
    char c = (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch;
    struct LMap { char c; const char* py1; uint8_t t1; const char* py2; uint8_t t2; };
    static const LMap LMAPS[26] = {
        {'A',"ei",1,nullptr,0}, {'B',"bi",4,nullptr,0}, {'C',"xi",1,nullptr,0}, {'D',"di",4,nullptr,0},
        {'E',"yi",4,nullptr,0}, {'F',"ai",4,"fu",5}, {'G',"ji",4,nullptr,0}, {'H',"ei",1,"chi",5},
        {'I',"ai",4,nullptr,0}, {'J',"zhei",4,nullptr,0}, {'K',"kei",1,nullptr,0}, {'L',"ai",4,"er",5},
        {'M',"ai",4,"mu",5}, {'N',"en",1,nullptr,0}, {'O',"ou",1,nullptr,0}, {'P',"pi",4,nullptr,0},
        {'Q',"qiu",1,nullptr,0}, {'R',"a",4,"er",5}, {'S',"ai",4,"si",5}, {'T',"ti",4,nullptr,0},
        {'U',"you",1,nullptr,0}, {'V',"wei",4,nullptr,0}, {'W',"da",4,"bu",5}, {'X',"ai",4,"ke",5},
        {'Y',"wai",1,nullptr,0}, {'Z',"zei",4,nullptr,0},
    };
    if (c >= 'A' && c <= 'Z') {
        const auto& m = LMAPS[c - 'A'];
        out.push({m.py1, m.t1, 0});
        if (m.py2) out.push({m.py2, m.t2, 0});
    }
}

static bool ascii_match_ci(const Vec<uint32_t>& s, int i, const char* pat) {
    int k = 0;
    while (pat[k]) {
        if (i + k >= s.n) return false;
        uint32_t c = s[i + k];
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c != (uint32_t)(unsigned char)pat[k]) return false;
        k++;
    }
    if (i + k < s.n && is_alpha(s[i + k])) return false;
    return true;
}

static void push_str(const char* s, Vec<char>& out) { while (*s) out.push(*s++); }

static bool run_standalone_model(const G2PModel& M, const char* text, Vec<char>& out_utf8) {
    Vec<uint32_t> raw, s;
    utf8_to_cp(text, raw);
    // Normalize fullwidth digits/ASCII
    for (int i = 0; i < raw.n; i++) {
        uint32_t c = raw[i];
        if (c >= 0xFF10 && c <= 0xFF19) c = c - 0xFF10 + '0';
        else if (c >= 0xFF21 && c <= 0xFF3A) c = c - 0xFF21 + 'A';
        else if (c >= 0xFF41 && c <= 0xFF5A) c = c - 0xFF41 + 'a';
        s.push(c);
    }

    Vec<Syl> syls;
    for (int i = 0; i < s.n; ) {
        uint32_t c = s[i];
        // Punctuation
        if (c==0x3001||c==0xFF0C||c==','||c==0x3002||c=='.'||c==0xFF1B||c==';'||c==0xFF1A||c==':') {
            if (syls.n > 0 && syls[syls.n - 1].sep == 0) syls[syls.n - 1].sep = 1;
            i++; continue;
        }
        if (c=='?'||c==0xFF1F) { if (syls.n > 0) syls[syls.n - 1].sep = 2; i++; continue; }
        if (c=='!'||c==0xFF01) { if (syls.n > 0) syls[syls.n - 1].sep = 3; i++; continue; }
        if (c==' ' || c=='\t' || c=='\n' || c=='\r' || c==0x3000) { i++; continue; }

        // Numbers (years before 年, decimals, percentages, integers)
        if (is_digit(c)) {
            int j = i;
            uint64_t val = 0;
            while (j < s.n && is_digit(s[j])) { val = val * 10ULL + (uint64_t)(s[j] - '0'); j++; }
            bool has_dot = (j + 1 < s.n && s[j] == '.' && is_digit(s[j + 1]));
            bool is_year = (j - i == 4 && !has_dot && j < s.n && s[j] == 0x5E74); // 年
            int start_n = syls.n;
            if (is_year) {
                for (int k = i; k < j; k++) emit_digit((int)(s[k] - '0'), syls);
            } else {
                // Check trailing %
                int pct_pos = j;
                if (has_dot) {
                    pct_pos = j + 1;
                    while (pct_pos < s.n && is_digit(s[pct_pos])) pct_pos++;
                }
                bool is_pct = (pct_pos < s.n && s[pct_pos] == '%');
                if (is_pct) {
                    syls.push({"bai", 3, 0}); syls.push({"fen", 1, 0}); syls.push({"zhi", 1, 0});
                }
                if (j - i <= 12) emit_int_mandarin(val, syls);
                else for (int k = i; k < j; k++) emit_digit((int)(s[k] - '0'), syls);
                if (has_dot) {
                    syls.push({"dian", 3, 0});
                    int k = j + 1;
                    while (k < s.n && is_digit(s[k])) { emit_digit((int)(s[k] - '0'), syls); k++; }
                    j = k;
                }
                if (is_pct) j = pct_pos + 1;
            }
            (void)start_n;
            i = j; continue;
        }

        // Common English tech terms / acronyms for natural mixed Chinese-English demos
        if (is_alpha(c)) {
            if (ascii_match_ci(s, i, "KB")) { syls.push({"kei",1,0}); syls.push({"bi",4,0}); i += 2; continue; }
            if (ascii_match_ci(s, i, "MB")) { syls.push({"zhao",4,0}); i += 2; continue; }
            if (ascii_match_ci(s, i, "GB")) { syls.push({"ji",4,0}); i += 2; continue; }
            if (ascii_match_ci(s, i, "WASM")) { syls.push({"wa",3,0}); syls.push({"sai",4,0}); syls.push({"mu",5,0}); i += 4; continue; }
            if (ascii_match_ci(s, i, "TTS")) { emit_ascii_letter('T', syls); emit_ascii_letter('T', syls); emit_ascii_letter('S', syls); i += 3; continue; }
            if (ascii_match_ci(s, i, "AI")) { emit_ascii_letter('A', syls); emit_ascii_letter('I', syls); i += 2; continue; }
            if (ascii_match_ci(s, i, "B")) { syls.push({"zi",4,0}); syls.push({"jie",2,0}); i += 1; continue; }
            if (ascii_match_ci(s, i, "HZ")) { syls.push({"he",4,0}); syls.push({"zi",1,0}); i += 2; continue; }
            if (ascii_match_ci(s, i, "ZHIMA")) { syls.push({"zhi",1,0}); syls.push({"ma",5,0}); i += 5; continue; }
            int j = i;
            while (j < s.n && is_alpha(s[j]) && j - i < 8) { emit_ascii_letter((char)s[j], syls); j++; }
            while (j < s.n && is_alpha(s[j])) j++;
            i = j; continue;
        }

        // Hanzi lookup with 16-bit SplitMix context override
        if (is_hanzi(c)) {
            int ki = bsearch_u32(M.cps, c);
            if (ki >= 0) {
                int nc = M.k_nc[ki], chosen = 0;
                if (nc > 1) {
                    uint32_t cp_p = (i > 0 && is_hanzi(s[i - 1])) ? s[i - 1] : 0;
                    uint32_t cp_n = (i + 1 < s.n && is_hanzi(s[i + 1])) ? s[i + 1] : 0;
                    uint32_t hs[3] = { ctx_hash16(3, cp_p, c, cp_n), ctx_hash16(2, 0, c, cp_n), ctx_hash16(1, cp_p, c, 0) };
                    if (nc == 2) {
                        for (int t = 0; t < 3; t++) {
                            if (bsearch_u32(M.ov2_keys, hs[t]) >= 0) { chosen = 1; break; }
                        }
                    } else {
                        for (int t = 0; t < 3; t++) {
                            int pos = bsearch_u32(M.ov3_keys, hs[t]);
                            if (pos >= 0 && M.ov3_vals[pos] < nc) { chosen = M.ov3_vals[pos]; break; }
                        }
                    }
                }
                int ent = M.k_off[ki] + chosen;
                syls.push({PINYIN_TABLE[M.k_py[ent]], M.k_tone[ent], 0});
            }
            i++; continue;
        }
        i++;
    }

    if (syls.n == 0) { out_utf8.push('\0'); return false; }

    // 0-byte Mandarin tone sandhi: 一 (yi) & 不 (bu)
    for (int k = 0; k < syls.n; k++) {
        if (syls[k].sep != 0 || k + 1 >= syls.n) continue;
        const char* py = syls[k].py;
        uint8_t nt = syls[k + 1].tone;
        if (std::strcmp(py, "yi") == 0 && syls[k].tone == 1) {
            // Skip ordinal 第 + 一, counting sequence 一二三
            if (k > 0 && std::strcmp(syls[k - 1].py, "di") == 0) continue;
            if (k + 2 < syls.n && std::strcmp(syls[k + 1].py, "er") == 0 && std::strcmp(syls[k + 2].py, "san") == 0) continue;
            if (k > 0 && k + 1 < syls.n && std::strcmp(syls[k - 1].py, syls[k + 1].py) == 0) syls[k].tone = 5;
            else if (nt == 4) syls[k].tone = 2;
            else if (nt >= 1 && nt <= 3) syls[k].tone = 4;
        } else if (std::strcmp(py, "bu") == 0 && syls[k].tone == 4) {
            if (k > 0 && k + 1 < syls.n && std::strcmp(syls[k - 1].py, syls[k + 1].py) == 0) syls[k].tone = 5;
            else if (nt == 4) syls[k].tone = 2;
        } else if (std::strcmp(py, "zhi") == 0 && std::strcmp(syls[k + 1].py, "ma") == 0) {
            syls[k + 1].tone = 5;
        }
    }

    // 0-byte 3rd-tone sandhi (runs of consecutive tone-3 within a phrase -> 2 2 ... 3)
    for (int k = 0; k < syls.n; ) {
        int j = k;
        while (j < syls.n && syls[j].tone == 3) {
            if (syls[j].sep != 0) { j++; break; }
            j++;
        }
        if (j - k >= 2) {
            for (int m = k; m < j - 1; m++) syls[m].tone = 2;
        }
        k = (j == k) ? k + 1 : j;
    }

    // Format output: e.g. `ni2 hao3 _ tian1 qi4 zhen1 hao3 ?`
    for (int k = 0; k < syls.n; k++) {
        if (k > 0) out_utf8.push(' ');
        push_str(syls[k].py, out_utf8);
        out_utf8.push((char)('0' + syls[k].tone));
        if (syls[k].sep == 1) { out_utf8.push(' '); out_utf8.push('_'); }
        else if (syls[k].sep == 2) { out_utf8.push(' '); out_utf8.push('?'); }
        else if (syls[k].sep == 3) { out_utf8.push(' '); out_utf8.push('!'); }
    }
    out_utf8.push('\0');
    return true;
}


namespace prosophor {

namespace {

struct LvdouModelState {
    Model model{};
    G2PModel g2p;
};

bool ReadAllBytes(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return false;
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    if (size <= 0) return false;
    file.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(size));
    file.read(reinterpret_cast<char*>(out.data()), size);
    return file.gcount() == size;
}

// 目录内挑模型文件：优先原名，否则取字典序第一个
std::filesystem::path FindModelFile(const std::filesystem::path& dir, const char* ext,
                                    const char* preferred) {
    std::error_code ec;
    std::filesystem::path first;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        std::error_code entry_ec;
        if (!entry.is_regular_file(entry_ec) || entry.path().extension() != ext) continue;
        if (preferred != nullptr && entry.path().filename() == preferred) return entry.path();
        if (first.empty() || entry.path().filename() < first.filename()) first = entry.path();
    }
    return first;
}

void FreeModel(Model& M) {
    std::free(M.e_ph);
    std::free(M.e_tone);
    std::free(M.e_brk);
    std::free(M.e_prev);
    std::free(M.dur_w);
    std::free(M.dur_b);
    std::free(M.p_in);
    std::free(M.p_pos);
    std::free(M.p_out);
    std::free(M.p_b);
    std::free(M.d_pos);
    std::free(M.out);
    std::free(M.out_b);
    std::free(M.phase);
    std::free(M.nmod);
    for (auto& block : M.blk) {
        std::free(block.dw);
        std::free(block.w1);
        std::free(block.w2);
        std::free(block.g);
        std::free(block.b);
        std::free(block.b1);
    }
    M = Model{};
}

// 纯拼音/字母数字时 lvdou 可直接吃 "ni2 hao3 _ ..." 这类拼音串
bool LooksLikePinyin(const std::string& text) {
    if (text.empty()) return false;
    bool has_alpha = false;
    for (unsigned char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) { has_alpha = true; continue; }
        if ((c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '?' || c == '!' ||
            c == '\'' || c == '\t' || c == '\n') {
            continue;
        }
        return false;
    }
    return has_alpha;
}

// 加载模型目录（优先 lvdou-89kb.lvd / g2p.zg2u，否则取第一个 *.lvd / *.zg2u；
// 也可直接传单个模型文件路径，另一份从同目录找）。失败返回 nullptr 并填 error。
LvdouModelState* CreateModelState(const std::string& model_dir, std::string& error) {
    if (model_dir.empty()) {
        error = "lvdou model_dir 未配置（目录需含 .lvd 语音模型与 .zg2u 拼音模型）";
        return nullptr;
    }
    std::filesystem::path dir(model_dir);
    std::error_code ec;
    std::filesystem::path lvd_path;
    std::filesystem::path g2p_path;
    if (std::filesystem::is_directory(dir, ec)) {
        lvd_path = FindModelFile(dir, ".lvd", "lvdou-89kb.lvd");
        g2p_path = FindModelFile(dir, ".zg2u", "g2p.zg2u");
    } else if (std::filesystem::is_regular_file(dir, ec)) {
        if (dir.extension() == ".lvd") {
            lvd_path = dir;
            g2p_path = FindModelFile(dir.parent_path(), ".zg2u", "g2p.zg2u");
        } else if (dir.extension() == ".zg2u") {
            g2p_path = dir;
            lvd_path = FindModelFile(dir.parent_path(), ".lvd", "lvdou-89kb.lvd");
        }
    }
    if (lvd_path.empty()) {
        error = "找不到 .lvd 语音模型: " + model_dir;
        return nullptr;
    }
    if (g2p_path.empty()) {
        error = "找不到 .zg2u 拼音模型（G2P）: " + model_dir;
        return nullptr;
    }

    std::vector<uint8_t> lvd_bytes;
    if (!ReadAllBytes(lvd_path, lvd_bytes)) {
        error = "读取 .lvd 模型失败: " + lvd_path.string();
        return nullptr;
    }
    auto state = std::make_unique<LvdouModelState>();
    if (!load(state->model, lvd_bytes.data(), static_cast<int>(lvd_bytes.size()))) {
        FreeModel(state->model);
        error = "解析 .lvd 模型失败: " + lvd_path.string();
        return nullptr;
    }

    std::vector<uint8_t> g2p_bytes;
    if (!ReadAllBytes(g2p_path, g2p_bytes) ||
        !state->g2p.load_mem(g2p_bytes.data(), static_cast<int>(g2p_bytes.size()))) {
        FreeModel(state->model);
        error = "解析 .zg2u 模型失败: " + g2p_path.string();
        return nullptr;
    }
    return state.release();
}

void DestroyModelState(LvdouModelState* state) {
    if (state == nullptr) return;
    FreeModel(state->model);
    delete state;   // G2PModel 的 Vec 析构负责释放
}

// ── 变声旋钮（对应上游 web/js/engine.js 的 tuner / mixdown / sayOne）──

constexpr double kSemi = 0.6931471805599453 / 12.0;   // 半音（ln2/12）

double VoiceHash(int i) {
    const double x = std::sin(i * 127.1 + 11.7) * 43758.5453;
    return x - std::floor(x);
}

// pitch 之后、render 之前：改 J.lf0（对数音高，相对 220Hz）与 J.tract（声道）
void ApplyVoiceTuner(const LvdouVoiceParams& voice, double extra_semitones,
                     double tract_multiplier, Job& job) {
    const double fps = static_cast<double>(SR) / HOP;
    const double lo = std::log(55.0 / 220.0), hi = std::log(1000.0 / 220.0);
    double mean = 0;
    for (int t = 0; t < job.T; ++t) mean += job.lf0[t];
    mean /= job.T;
    for (int t = 0; t < job.T; ++t) {
        const double wob = voice.shake * (std::sin(t / fps * 2 * PI * 8.5) +
                                          0.4 * std::sin(t / fps * 2 * PI * 13.1));
        double value = mean + (job.lf0[t] - mean) * voice.range +
                       (voice.pitch + extra_semitones + wob) * kSemi;
        if (value < lo) value = lo;
        if (value > hi) value = hi;
        job.lf0[t] = static_cast<float>(value);
        job.tract[t] = static_cast<float>(voice.tract * tract_multiplier);
    }
}

// 声带(h) + 气流(n) 混合，说话段 RMS 归一后 tanh 限幅（与 web 的 mixdown 一致）
void Mixdown(const float* h, const float* n, int samples, float cord, float air,
             std::vector<float>& out) {
    out.resize(static_cast<size_t>(samples));
    const double quiet = 0.6 + 0.4 * std::min(1.0f, cord);
    for (int i = 0; i < samples; ++i) out[i] = h[i] * cord + n[i] * air;

    double max_energy = 0;
    std::vector<double> levels;
    levels.reserve(static_cast<size_t>(samples / HOP + 1));
    for (int i = 0; i + HOP <= samples; i += HOP) {
        double energy = 0;
        for (int j = i; j < i + HOP; ++j) energy += static_cast<double>(out[j]) * out[j];
        levels.push_back(energy / HOP);
        if (levels.back() > max_energy) max_energy = levels.back();
    }
    double sum = 0;
    int count = 0;
    for (double energy : levels) {
        if (energy > max_energy * 0.01) { sum += energy; ++count; }
    }
    const double rms = count > 0 ? std::sqrt(sum / count) : 0.0;
    const double gain = rms > 1e-5 ? 0.17 * quiet / rms : 0.0;
    for (int i = 0; i < samples; ++i) out[i] = std::tanh(out[i] * gain);
}

// 合成一遍（单声部）：plan → set_speed → pitch → tuner → render → mixdown
bool RenderVoice(LvdouModelState& state, const char* pinyin, const LvdouVoiceParams& voice,
                 double extra_semitones, double tract_multiplier, double speed_scale,
                 uint32_t seed, std::vector<float>& out, std::string& error) {
    Arena arena;
    Job job;
    if (!plan(state.model, job, arena, pinyin) || job.L <= 0) {
        error = "lvdou plan 失败（无有效拼音）";
        return false;
    }
    set_speed(job, static_cast<float>(voice.speed * speed_scale));
    if (!pitch(state.model, job, arena)) {
        error = "lvdou pitch 失败";
        return false;
    }
    ApplyVoiceTuner(voice, extra_semitones, tract_multiplier, job);
    if (!render(state.model, job, arena, nullptr, seed) || job.h == nullptr || job.n == nullptr) {
        error = "lvdou render 失败";
        return false;
    }
    Mixdown(job.h, job.n, job.T * HOP, voice.cord, voice.air, out);
    return true;
}

// 文本（汉字/标点；纯拼音/字母数字串直接按拼音处理）→ 24 kHz 单声道 int16 PCM
bool SynthesizeWithState(LvdouModelState& state, const std::string& text,
                         const LvdouVoiceParams& voice, std::vector<int16_t>& out_pcm,
                         std::string& error) {
    if (text.empty()) {
        error = "空文本";
        return false;
    }

    // 1) 汉字 → 带声调拼音串（芝麻 G2P）；纯拼音文本直接使用
    std::string pinyin;
    {
        Vec<char> out;
        if (run_standalone_model(state.g2p, text.c_str(), out) && out.n > 0) {
            pinyin.assign(out.d, out.n > 0 ? static_cast<size_t>(out.n - 1) : 0);
        }
    }
    if (pinyin.empty()) {
        if (!LooksLikePinyin(text)) {
            error = "没有可朗读的汉字/拼音";
            return false;
        }
        pinyin = text;
    }

    // 2) 主声部
    std::vector<float> pcm;
    if (!RenderVoice(state, pinyin.c_str(), voice, 0.0, 1.0, 1.0, 1u, pcm, error)) {
        return false;
    }

    // 3) 多声部（crowd >= 2）：每个成员音高/声道/快慢/开口时间略有不同，叠加后归一
    const int members = voice.crowd > 1 ? voice.crowd : 1;
    if (members > 1) {
        std::vector<float> mixed(pcm.size() + static_cast<size_t>(SR * 0.3), 0.0f);
        auto add_at = [&mixed](const std::vector<float>& src, size_t at, float gain) {
            for (size_t i = 0; i < src.size() && at + i < mixed.size(); ++i) {
                mixed[at + i] += src[i] * gain;
            }
        };
        add_at(pcm, 0, 1.0f);
        std::vector<float> member;
        for (int k = 1; k < members; ++k) {
            const double up = VoiceHash(k) * 2.0 - 1.0;
            const size_t offset = static_cast<size_t>(VoiceHash(k + 80) * 0.07 * SR);
            std::string member_error;
            if (!RenderVoice(state, pinyin.c_str(), voice, up * 7.0, std::pow(1.2, up),
                             1.0 + (VoiceHash(k + 40) - 0.5) * 0.04,
                             static_cast<uint32_t>(k * 7919 + 1), member, member_error)) {
                continue;   // 单个成员失败不影响主声部
            }
            add_at(member, offset, 0.75f);
        }
        const float g = 1.5f / std::sqrt(static_cast<float>(members));
        for (auto& v : mixed) v = std::tanh(v * g);
        pcm.swap(mixed);
    }

    // 4) 转 int16
    out_pcm.resize(pcm.size());
    for (size_t i = 0; i < pcm.size(); ++i) {
        float value = pcm[i];
        value = value < -1.0f ? -1.0f : value > 1.0f ? 1.0f : value;
        out_pcm[i] = static_cast<int16_t>(std::lrintf(value * 32767.0f));
    }
    return true;
}

// ── 唱歌 / 说唱（对应上游 web/js/engine.js 的 sing / rap 与 songs.js）──

constexpr int kIniLo = 8, kIniHi = 28;   // 声母 id 区间（与 phonemes.py 一致）
constexpr int kFinLo = 29, kErTail = 35, kPauId = 5;
constexpr float kLeadFrames = 24.0f;     // 开头留给第一个声母的帧数（web 的 LEAD）

bool IsIniId(int id) { return id >= kIniLo && id <= kIniHi; }

bool IsErTail(const int* ids, const int* tones, int i) {
    return ids[i] == kErTail && tones[i] == 5 && i > 0 && ids[i - 1] >= kFinLo;
}

// 韵母落拍点、声母提前出：按 onset（帧）重排每个音素的时长（web 的 onBeat）
void ApplyOnBeatTiming(Job& J, const std::vector<float>& onset) {
    const int L = J.L;
    std::vector<int> nat(J.dur, J.dur + L);
    std::vector<int> vow;
    for (int i = 0; i < L; ++i) {
        if (J.ids[i] >= kFinLo && !IsErTail(J.ids, J.tones, i)) vow.push_back(i);
    }
    if (vow.empty() || onset.size() < vow.size()) return;
    std::vector<int> ini(vow.size(), -1);
    std::vector<float> lead(vow.size(), 0.0f);
    for (size_t k = 0; k < vow.size(); ++k) {
        const int prev = vow[k] - 1;
        if (prev >= 0 && IsIniId(J.ids[prev])) ini[k] = prev;
        if (ini[k] < 0) continue;
        const float gap = k ? (onset[k] - onset[k - 1]) * 0.42f : 13.0f;
        lead[k] = std::min({static_cast<float>(nat[ini[k]]), 13.0f, gap});
    }
    std::vector<float> d(static_cast<size_t>(L), 0.0f);
    const int first = ini[0] < 0 ? vow[0] : ini[0];
    for (int i = 0; i < first; ++i) d[i] = (onset[0] - lead[0]) / first;
    for (size_t k = 0; k < vow.size(); ++k) {
        const int i = vow[k];
        if (ini[k] >= 0) d[ini[k]] = lead[k];
        float room = (k + 1 < vow.size() ? onset[k + 1] - lead[k + 1] : onset[k + 1]) - onset[k];
        int j = i + 1;
        if (j < L && IsErTail(J.ids, J.tones, j)) {
            d[j] = std::min(12.0f, room * 0.4f);
            room -= d[j];
            ++j;
        }
        if (j < L && J.ids[j] < kIniLo) {   // 句末留一口气
            const float rest = std::min(14.0f, room * 0.3f);
            room -= rest;
            d[j] = J.ids[j] == kPauId ? rest : rest + 14.0f;
        }
        d[i] = room;
    }
    float acc = 0;
    int last = 0;
    for (int i = 0; i < L; ++i) {
        acc += std::max(d[i], 0.01f);
        const int e = std::max(last + 1, static_cast<int>(std::lround(acc)));
        J.dur[i] = e - last;
        last = e;
    }
}

// 拼音串 → 音节列表（跳过 _ ? ! 等标点 token）
std::vector<std::string> SplitPinyinSyllables(const std::string& pinyin) {
    std::vector<std::string> out;
    std::string token;
    for (size_t i = 0; i <= pinyin.size(); ++i) {
        const char c = i < pinyin.size() ? pinyin[i] : ' ';
        if (c == ' ' || c == '\t' || c == '\n') {
            bool has_alpha = false;
            for (char ch : token) {
                if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
                    has_alpha = true;
                    break;
                }
            }
            if (has_alpha) out.push_back(token);
            token.clear();
        } else {
            token += c;
        }
    }
    return out;
}

struct LvdouSongLine {
    std::vector<int> degrees;
    std::vector<float> beats;
};

struct LvdouSong {
    int key;
    int bpm;
    const char* lyrics;   // 内置歌词（字数与音符一一对应）
    std::vector<LvdouSongLine> lines;
};

// 上游 web/js/songs.js 的 5 首曲子（旋律均属公有领域）
const std::vector<LvdouSong>& LvdouSongs() {
    static const std::vector<LvdouSong> songs = {
        // 小星星
        {57, 104, "一颗绿豆圆又圆，泡进水里睡一天。", {
            {{0, 0, 4, 4, 5, 5, 4}, {1, 1, 1, 1, 1, 1, 2}},
            {{3, 3, 2, 2, 1, 1, 0}, {1, 1, 1, 1, 1, 1, 2}}}},
        // 两只老虎
        {57, 126, "一颗绿豆，一颗绿豆，圆滚滚，圆滚滚。泡在清清水里，盖上棉花被子，发芽了，发芽了。", {
            {{0, 1, 2, 0}, {1, 1, 1, 1}},
            {{0, 1, 2, 0}, {1, 1, 1, 1}},
            {{2, 3, 4}, {1, 1, 2}},
            {{2, 3, 4}, {1, 1, 2}},
            {{4, 5, 4, 3, 2, 0}, {0.5f, 0.5f, 0.5f, 0.5f, 1, 1}},
            {{4, 5, 4, 3, 2, 0}, {0.5f, 0.5f, 0.5f, 0.5f, 1, 1}},
            {{0, -3, 0}, {1, 1, 2}},
            {{0, -3, 0}, {1, 1, 2}}}},
        // 生日快乐
        {60, 108, "祝你生日快乐，祝你生日快乐，祝绿豆生日快乐，祝你生日快乐。", {
            {{-3, -3, -2, -3, 0, -1}, {0.5f, 0.5f, 1, 1, 1, 2}},
            {{-3, -3, -2, -3, 1, 0}, {0.5f, 0.5f, 1, 1, 1, 2}},
            {{-3, -3, 4, 2, 0, -1, -2}, {0.5f, 0.5f, 1, 1, 1, 1, 1}},
            {{3, 3, 2, 0, 1, 0}, {0.5f, 0.5f, 1, 1, 1, 2}}}},
        // 铃儿响叮当
        {57, 160, "绿豆汤，绿豆汤，冰镇绿豆汤，大家快来端起小碗，一口全部喝光。", {
            {{2, 2, 2}, {1, 1, 2}},
            {{2, 2, 2}, {1, 1, 2}},
            {{2, 4, 0, 1, 2}, {1, 1, 1.5f, 0.5f, 4}},
            {{3, 3, 3, 3, 3, 2, 2, 2}, {1, 1, 1.5f, 0.5f, 1, 1, 1.5f, 0.5f}},
            {{2, 1, 1, 2, 1, 4}, {1, 1, 1, 1, 2, 2}}}},
        // 欢乐颂
        {57, 126, "绿豆绿豆多么可爱，圆圆滚滚真精彩，大家围着锅边坐好，等它开花端上来。", {
            {{2, 2, 3, 4, 4, 3, 2, 1}, {1, 1, 1, 1, 1, 1, 1, 1}},
            {{0, 0, 1, 2, 2, 1, 1}, {1, 1, 1, 1, 1.5f, 0.5f, 2}},
            {{2, 2, 3, 4, 4, 3, 2, 1}, {1, 1, 1, 1, 1, 1, 1, 1}},
            {{0, 0, 1, 2, 1, 0, 0}, {1, 1, 1, 1, 1.5f, 0.5f, 2}}}},
    };
    return songs;
}

int DegreeToMidi(int degree, int key) {
    static const int kScale[7] = {0, 2, 4, 5, 7, 9, 11};
    const int idx = ((degree % 7) + 7) % 7;
    const int oct = static_cast<int>(std::floor(degree / 7.0));
    return key + kScale[idx] + 12 * oct;
}

void FloatPcmToInt16(const std::vector<float>& pcm, std::vector<int16_t>& out) {
    out.resize(pcm.size());
    for (size_t i = 0; i < pcm.size(); ++i) {
        out[i] = static_cast<int16_t>(
            std::lrintf(std::clamp(pcm[i], -1.0f, 1.0f) * 32767.0f));
    }
}

// 唱歌：按乐谱唱（随机挑一首内置歌；text 作为歌词，字少补「啦」、字多截断）
bool SingWithState(LvdouModelState& state, const std::string& text,
                   const LvdouVoiceParams& voice, std::vector<int16_t>& out_pcm,
                   std::string& error) {
    static std::mt19937 rng(std::random_device{}());
    const auto& songs = LvdouSongs();
    const LvdouSong& song =
        songs[std::uniform_int_distribution<size_t>(0, songs.size() - 1)(rng)];

    // 歌词 → 拼音音节
    const std::string lyric = text.empty() ? std::string(song.lyrics) : text;
    std::string raw_pinyin;
    {
        Vec<char> out;
        if (run_standalone_model(state.g2p, lyric.c_str(), out) && out.n > 0) {
            raw_pinyin.assign(out.d, static_cast<size_t>(out.n - 1));
        }
    }
    const std::vector<std::string> syllables = SplitPinyinSyllables(raw_pinyin);

    // 展平乐谱（每个音符 = midi + 拍数），按行拼拼音串（字不够就用 la1）
    std::vector<int> notes;
    std::vector<float> beats;
    std::vector<size_t> line_counts;
    for (const auto& line : song.lines) {
        line_counts.push_back(line.degrees.size());
        for (size_t i = 0; i < line.degrees.size(); ++i) {
            notes.push_back(DegreeToMidi(line.degrees[i], song.key));
            beats.push_back(line.beats[i]);
        }
    }
    if (notes.empty()) {
        error = "歌谱为空";
        return false;
    }
    std::string pinyin;
    size_t si = 0;
    for (size_t li = 0; li < line_counts.size(); ++li) {
        if (li > 0) pinyin += " _ ";
        for (size_t i = 0; i < line_counts[li]; ++i) {
            if (i > 0) pinyin += ' ';
            pinyin += si < syllables.size() ? syllables[si] : std::string("la1");
            ++si;
        }
    }

    // 节拍：onset = 每个音符的起始帧（LEAD 帧起）
    const double fps = static_cast<double>(SR) / HOP;
    const double beat_frames = 60.0 / song.bpm * fps;
    std::vector<float> onset;
    onset.push_back(kLeadFrames);
    for (float b : beats) {
        onset.push_back(onset.back() + static_cast<float>(b * beat_frames));
    }

    Arena arena;
    Job job;
    if (!plan(state.model, job, arena, pinyin.c_str()) || job.L <= 0) {
        error = "lvdou plan 失败（无有效拼音）";
        return false;
    }
    ApplyOnBeatTiming(job, onset);
    if (!pitch(state.model, job, arena)) {
        error = "lvdou pitch 失败";
        return false;
    }
    {
        const int T = job.T;
        const int nlen = static_cast<int>(notes.size());
        const float shift = voice.pitch;            // 半音移调
        const bool robot = voice.range <= 0.0f;
        const double vib = 0.28;
        std::vector<float> tgt(static_cast<size_t>(T));
        for (int t = 0, k = 0; t < T; ++t) {
            while (k + 1 < nlen && t >= onset[k + 1] - 4.0f) ++k;
            tgt[t] = static_cast<float>(notes[k]) + shift;
        }
        for (int t = 0, k = 0; t < T; ++t) {
            float s = 0, w = 0;   // 9 点平滑：音符之间滑音
            for (int j = -4; j <= 4; ++j) {
                const float g = robot ? (j == 0 ? 1.0f : 0.0f)
                                      : static_cast<float>(1.0 + std::cos(PI * j / 5.0));
                const int idx = t + j < 0 ? 0 : (t + j >= T ? T - 1 : t + j);
                s += g * tgt[idx];
                w += g;
            }
            while (k + 1 < nlen && t >= onset[k + 1]) ++k;
            const double depth = robot ? 0.0
                : vib * (0.25 + (beats[k] >= 1.5f
                    ? std::clamp((t - onset[k] - 14.0f) / 25.0f, 0.0f, 1.0f) : 0.0f));
            const double midi = s / w + depth * std::sin(2 * PI * 5.6 * t / fps + 1.0);
            const double lf0 = std::clamp((midi - 57.0) * kSemi,
                                          std::log(55.0 / 220.0), std::log(1000.0 / 220.0));
            job.lf0[t] = static_cast<float>(lf0);
            job.net[t] = static_cast<float>(std::clamp(lf0, -0.45, 0.75));   // 音色网络训练见过的范围
            job.tract[t] = voice.tract;
        }
    }
    if (!render(state.model, job, arena, nullptr, 1u) || job.h == nullptr || job.n == nullptr) {
        error = "lvdou render 失败";
        return false;
    }
    std::vector<float> pcm;
    Mixdown(job.h, job.n, job.T * HOP, 1.0f, 1.0f, pcm);
    FloatPcmToInt16(pcm, out_pcm);
    return true;
}

// 说唱：音节落在十六分音符上，音高仍为说话音高（web 的 rap；bpm 96）
bool RapWithState(LvdouModelState& state, const std::string& text,
                  const LvdouVoiceParams& voice, std::vector<int16_t>& out_pcm,
                  std::string& error) {
    static const char* kDefaultRap =
        "我是绿豆个头很小\n说起话来一点不少\n不用联网不用排队\n打开网页马上就会";
    const std::string lyric = text.empty() ? std::string(kDefaultRap) : text;

    const double fps = static_cast<double>(SR) / HOP;
    const double beat_frames = 60.0 / 96.0 * fps;
    const double step = beat_frames / 4.0;   // 十六分音符

    std::vector<std::string> line_pinyin;
    std::vector<float> onset;
    int line_index = 0;
    auto flush_line = [&](const std::string& line) {
        std::string raw;
        {
            Vec<char> out;
            if (run_standalone_model(state.g2p, line.c_str(), out) && out.n > 0) {
                raw.assign(out.d, static_cast<size_t>(out.n - 1));
            }
        }
        const std::vector<std::string> syl = SplitPinyinSyllables(raw);
        if (syl.empty()) return;
        std::string joined;
        for (size_t i = 0; i < syl.size(); ++i) {
            if (i) joined += ' ';
            joined += syl[i];
            float at = static_cast<float>(i) * 14.0f / static_cast<float>(syl.size());
            if (syl.size() <= 14) at = std::floor(at);
            onset.push_back(kLeadFrames + (line_index * 16 + at) * static_cast<float>(step));
        }
        line_pinyin.push_back(joined);
        ++line_index;
    };
    std::string line_text;
    for (size_t i = 0; i <= lyric.size() && line_index < 8; ++i) {
        const char c = i < lyric.size() ? lyric[i] : '\n';
        if (c == '\n' || c == '\r') {
            if (!line_text.empty()) flush_line(line_text);
            line_text.clear();
        } else {
            line_text += c;
        }
    }
    if (onset.empty()) {
        error = "说唱文本无有效拼音";
        return false;
    }
    onset.push_back(kLeadFrames + (line_index * 16 - 1) * static_cast<float>(step));

    std::string pinyin;
    for (size_t i = 0; i < line_pinyin.size(); ++i) {
        if (i) pinyin += " _ ";
        pinyin += line_pinyin[i];
    }

    Arena arena;
    Job job;
    if (!plan(state.model, job, arena, pinyin.c_str()) || job.L <= 0) {
        error = "lvdou plan 失败（无有效拼音）";
        return false;
    }
    ApplyOnBeatTiming(job, onset);
    if (!pitch(state.model, job, arena)) {
        error = "lvdou pitch 失败";
        return false;
    }
    LvdouVoiceParams rap_voice = voice;
    rap_voice.range *= 1.2f;   // 说唱起伏略大（web 的 rap）
    ApplyVoiceTuner(rap_voice, 0.0, 1.0, job);
    if (!render(state.model, job, arena, nullptr, 1u) || job.h == nullptr || job.n == nullptr) {
        error = "lvdou render 失败";
        return false;
    }
    std::vector<float> pcm;
    Mixdown(job.h, job.n, job.T * HOP, voice.cord, voice.air, pcm);
    FloatPcmToInt16(pcm, out_pcm);
    return true;
}

}  // namespace

bool ApplyLvdouVoicePreset(const std::string& preset, LvdouVoiceParams& voice) {
    // 上游 web/js/engine.js 的 VOICES（id / 中文名 均可）
    if (preset == "lvdou" || preset == "绿豆") {
        voice = LvdouVoiceParams{};
        return true;
    }
    if (preset == "whisper" || preset == "悄悄话") {
        voice = LvdouVoiceParams{};
        voice.cord = 0.0f;
        voice.speed = 0.95f;
        return true;
    }
    if (preset == "robot" || preset == "机器人") {
        voice = LvdouVoiceParams{};
        voice.range = 0.0f;
        return true;
    }
    if (preset == "child" || preset == "小朋友") {
        voice = LvdouVoiceParams{};
        voice.pitch = 6.5f;
        voice.tract = 1.2f;
        return true;
    }
    if (preset == "uncle" || preset == "大叔") {
        voice = LvdouVoiceParams{};
        voice.pitch = -10.0f;
        voice.tract = 0.84f;
        return true;
    }
    if (preset == "giant" || preset == "巨人") {
        voice = LvdouVoiceParams{};
        voice.pitch = -15.0f;
        voice.tract = 0.7f;
        voice.speed = 0.75f;
        return true;
    }
    if (preset == "elf" || preset == "小精灵") {
        voice = LvdouVoiceParams{};
        voice.pitch = 12.0f;
        voice.tract = 1.38f;
        voice.speed = 1.2f;
        return true;
    }
    if (preset == "drama" || preset == "戏精") {
        voice = LvdouVoiceParams{};
        voice.pitch = 1.0f;
        voice.range = 2.0f;
        voice.speed = 0.95f;
        return true;
    }
    if (preset == "sleepy" || preset == "没睡醒") {
        voice = LvdouVoiceParams{};
        voice.pitch = -4.0f;
        voice.range = 0.45f;
        voice.speed = 0.65f;
        voice.air = 2.2f;
        voice.tract = 0.95f;
        return true;
    }
    if (preset == "cold" || preset == "冻僵了") {
        voice = LvdouVoiceParams{};
        voice.pitch = 2.0f;
        voice.shake = 1.6f;
        voice.air = 1.6f;
        voice.speed = 0.9f;
        return true;
    }
    if (preset == "crowd" || preset == "一群绿豆") {
        voice = LvdouVoiceParams{};
        voice.crowd = 12;
        return true;
    }
    return false;
}

void RandomizeLvdouVoice(LvdouVoiceParams& voice) {
    static std::mt19937 rng(std::random_device{}());
    auto roll = [](float lo, float hi) {
        return std::uniform_real_distribution<float>(lo, hi)(rng);
    };
    auto round2 = [](float v) { return std::round(v * 50.0f) / 50.0f; };
    voice = LvdouVoiceParams{};
    voice.pitch = std::round(roll(-12.0f, 12.0f) * 2.0f) / 2.0f;   // 0.5 半音步进
    voice.range = round2(roll(0.5f, 1.6f));
    voice.tract = round2(roll(0.85f, 1.3f));
    voice.cord = round2(roll(0.5f, 1.5f));
    voice.air = round2(roll(0.5f, 1.8f));
    voice.shake = round2(roll(0.0f, 1.2f));
    voice.crowd = 1;
    voice.speed = round2(roll(0.85f, 1.15f));
}

const std::vector<std::string>& LvdouPresetIds() {
    static const std::vector<std::string> ids = {
        "lvdou", "whisper", "robot", "child", "uncle", "giant",
        "elf", "drama", "sleepy", "cold", "crowd", "random"};
    return ids;
}

struct LvdouTtsProvider::Impl {
    std::string model_dir;
    LvdouVoiceParams voice;
    std::mutex mutex;
    LvdouModelState* state = nullptr;

    // 首次使用/预热时加载 .lvd + .zg2u（幂等）
    bool EnsureReady(std::string& error) {
        if (state != nullptr) return true;
        state = CreateModelState(model_dir, error);
        if (state == nullptr) {
            LOG_ERROR("[LvdouTts] {}", error.c_str());
            return false;
        }
        LOG_INFO("[LvdouTts] ready model_dir={} speed={:.2f} pitch={:.1f} range={:.2f} "
                 "tract={:.2f} cord={:.2f} air={:.2f} shake={:.1f} crowd={}",
                 model_dir.c_str(), voice.speed, voice.pitch, voice.range, voice.tract,
                 voice.cord, voice.air, voice.shake, voice.crowd);
        return true;
    }
};

LvdouTtsProvider::LvdouTtsProvider(std::string model_dir, LvdouVoiceParams voice)
    : impl_(std::make_unique<Impl>()) {
    impl_->model_dir = std::move(model_dir);
    if (voice.speed <= 0.0f) voice.speed = 1.0f;
    impl_->voice = voice;
}

LvdouTtsProvider::~LvdouTtsProvider() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    DestroyModelState(impl_->state);
    impl_->state = nullptr;
}

bool LvdouTtsProvider::WarmUp(std::string& error) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->EnsureReady(error);
}

TtsResponse LvdouTtsProvider::Synthesize(const TtsRequest& request) {
    TtsResponse response;
    // 唱歌/说唱可以不带文本（用内置歌词 / 说唱词）
    if (request.text.empty() && request.style.empty()) {
        response.error_msg = "空文本";
        return response;
    }

    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::string error;
    if (!impl_->EnsureReady(error)) {
        response.error_msg = std::move(error);
        return response;
    }

    const auto start = SteadyClock::Now();
    // role 级 voice：preset id / 中文名 / "random" → 本次用该模板；
    // 未知值（如其他 provider 遗留的 voice 名）→ 用 provider 配置的默认音色
    LvdouVoiceParams voice = impl_->voice;
    if (!request.voice.empty()) {
        LvdouVoiceParams preset_voice;
        if (request.voice == "random" || request.voice == "随机") {
            RandomizeLvdouVoice(preset_voice);
            voice = preset_voice;
        } else if (ApplyLvdouVoicePreset(request.voice, preset_voice)) {
            voice = preset_voice;
        }
    }
    std::vector<int16_t> pcm;
    bool ok = false;
    if (request.style == "sing") {
        ok = SingWithState(*impl_->state, request.text, voice, pcm, error);
    } else if (request.style == "rap") {
        ok = RapWithState(*impl_->state, request.text, voice, pcm, error);
    } else {
        ok = SynthesizeWithState(*impl_->state, request.text, voice, pcm, error);
    }
    if (!ok) {
        response.error_msg = std::move(error);
        LOG_ERROR("[LvdouTts] {}", response.error_msg.c_str());
        return response;
    }

    response.success = true;
    response.pcm = std::move(pcm);
    response.sample_rate = 24000;   // 模型固定输出
    response.channels = 1;

    LOG_INFO("[LvdouTts] {} 字 -> {} 采样 ({}ms){}",
             static_cast<int>(request.text.size()),
             static_cast<int>(response.pcm.size()),
             static_cast<int64_t>(SteadyClock::ElapsedMillis(start)),
             request.style.empty() ? "" : (" [" + request.style + "]").c_str());
    return response;
}

}  // namespace prosophor
