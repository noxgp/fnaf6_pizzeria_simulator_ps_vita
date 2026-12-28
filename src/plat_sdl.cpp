// FNaF 6: Pizzeria Simulator Vita port - SDL2 platform: rendering, audio, input, main loop
#include "run.hpp"
#include <SDL2/SDL.h>
#include <cstdarg>
#include <list>
#include <unordered_set>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>
#include <psp2/io/stat.h>
#include <psp2/apputil.h>
#include <psp2/touch.h>
#include <psp2/ctrl.h>
#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>
#include <deque>
#include <map>
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include "lz4.h"
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

// ------------------------------------------------------------ paths / log
#ifdef __vita__
extern "C" { int _newlib_heap_size_user = 112 * 1024 * 1024; }
static std::string DATA_DIR_S = "app0:data/";
#define DATA_DIR DATA_DIR_S.c_str()
static const char* FONT_DIR = "app0:data/";
static const char* SAVE_DIR = "ux0:data/fnafps/";
#else
static std::string DATA_DIR_S = "fnafps_data/game/";
static std::string SAVE_DIR_S = "save/";
static std::string FONT_DIR_S = "vpk/data/";
#define FONT_DIR FONT_DIR_S.c_str()
#define DATA_DIR DATA_DIR_S.c_str()
#define SAVE_DIR SAVE_DIR_S.c_str()
#endif
static FILE* gLog = nullptr;
void logf_(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    char buf[2048]; vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    if (!gLog) gLog = fopen((std::string(SAVE_DIR) + "log.txt").c_str(), "w");
    if (gLog) { fputs(buf, gLog); fflush(gLog); }
#ifndef __vita__
    fputs(buf, stderr);
#endif
}
std::string data_path(const char* n) { return std::string(DATA_DIR) + n; }
std::string font_path(const char* n) { return std::string(FONT_DIR) + n; }
std::string save_path(const char* n) { return std::string(SAVE_DIR) + n; }
uint64_t now_ms() { return SDL_GetTicks64(); }

static std::vector<uint8_t> readFile(const std::string& p) {
    std::vector<uint8_t> v; FILE* f = fopen(p.c_str(), "rb"); if (!f) return v;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    v.resize(n); if (n && fread(v.data(), 1, n, f) != (size_t)n) v.clear(); fclose(f); return v;
}

// ------------------------------------------------------------ graphics
namespace gfx {
static SDL_Window* win = nullptr;
static SDL_Renderer* ren = nullptr;
static SDL_Surface* headSurf = nullptr;
static int AW = 1024, AH = 768, SW = 960, SH = 544;
static float scx = 1, scy = 1;
static FILE* pak = nullptr;
static bool pakLZ4 = false;
static std::vector<ImgInfo> infos;
struct Tex { SDL_Texture* t = nullptr; size_t bytes = 0; std::list<int>::iterator it; };
static std::unordered_map<int, Tex> texs;
static std::list<int> lru;
static size_t texBytes = 0;
#ifdef __vita__
static size_t TEX_BUDGET = 190u << 20;
#else
static size_t TEX_BUDGET = 400u << 20;
#endif
static std::unordered_map<int, std::vector<uint8_t>> masks;
static size_t maskBytes = 0;
static const std::map<int, FontDef>* fontDefs = nullptr;

void setFonts(const std::map<int, FontDef>* f) { fontDefs = f; }

bool init(int appW, int appH, int screenW, int screenH) {
    AW = appW; AH = appH; SW = screenW; SH = screenH;
    bool headless = getenv("FNAF_HEADLESS") != nullptr;
    if (headless) {
        headSurf = SDL_CreateRGBSurfaceWithFormat(0, SW, SH, 32, SDL_PIXELFORMAT_ABGR8888);
        ren = SDL_CreateSoftwareRenderer(headSurf);
    } else {
        win = SDL_CreateWindow("FNaF 6: Pizzeria Simulator", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SW, SH, SDL_WINDOW_SHOWN);
        if (!win) { LOG("window: %s\n", SDL_GetError()); return false; }
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    }
    if (!ren) { LOG("renderer: %s\n", SDL_GetError()); return false; }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    scx = (float)SW / AW; scy = (float)SH / AH;
    SDL_RenderSetScale(ren, scx, scy);
    pak = fopen(data_path("images.pak").c_str(), "rb");
    if (!pak) { LOG("no images.pak\n"); return true; }
    char hdr[8]; fread(hdr, 1, 8, pak);
    pakLZ4 = memcmp(hdr, "F3PZ", 4) == 0;
    uint32_t n; memcpy(&n, hdr + 4, 4);
    infos.resize(n);
    std::vector<uint8_t> tab(n * 28); fread(tab.data(), 1, tab.size(), pak);
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* e = &tab[i * 28];
        ImgInfo& ii = infos[i];
        memcpy(&ii.off, e, 4); memcpy(&ii.sz, e + 4, 4);
        uint16_t u[5]; memcpy(u, e + 8, 10); int16_t s[4]; memcpy(s, e + 18, 8);
        ii.tf = u[0]; ii.tw = u[1]; ii.th = u[2]; ii.w = u[3]; ii.h = u[4]; ii.hx = s[0]; ii.hy = s[1]; ii.ax = s[2]; ii.ay = s[3];
    }
    LOG("pak images %u\n", n);
    return true;
}
void shutdown() { if (pak) fclose(pak); }
const ImgInfo* info(int h) { if (h < 0 || h >= (int)infos.size() || infos[h].sz == 0) return nullptr; return &infos[h]; }

static void evict() {
    while (texBytes > TEX_BUDGET && !lru.empty()) {
        int h = lru.back(); lru.pop_back();
        auto it = texs.find(h);
        if (it != texs.end()) { SDL_DestroyTexture(it->second.t); texBytes -= it->second.bytes; texs.erase(it); }
    }
}
void flushCache() { for (auto& kv : texs) SDL_DestroyTexture(kv.second.t); texs.clear(); lru.clear(); texBytes = 0; }

static size_t rawSize(const ImgInfo* ii) { return (size_t)((ii->tw + 7) & ~7) * ii->th * (ii->tf == 1 ? 4 : 2); }
// read one image from the pack (and unpack it if the pack is LZ4-compressed)
static std::vector<uint8_t> readBlob(FILE* f, const ImgInfo* ii) {
    std::vector<uint8_t> b(ii->sz);
    fseek(f, ii->off, SEEK_SET);
    if (fread(b.data(), 1, ii->sz, f) != ii->sz) return {};
    if (!pakLZ4) return b;
    std::vector<uint8_t> raw(rawSize(ii));
    int n = LZ4_decompress_safe((const char*)b.data(), (char*)raw.data(), (int)b.size(), (int)raw.size());
    if (n != (int)raw.size()) return {};
    return raw;
}
static std::vector<uint8_t> blobOf(int h) {
    const ImgInfo* ii = info(h); if (!ii) return {};
    return readBlob(pak, ii);
}

// ---- background prefetch: a thread reads texture data, the main loop uploads it
static SDL_Thread* pfThread = nullptr;
static SDL_mutex* pfMutex = nullptr;
static std::vector<int> pfList;
static std::vector<std::pair<int, std::vector<uint8_t>>> pfReady;
static size_t pfReadyBytes = 0;
static volatile bool pfStop = false, pfDone = true;
static SDL_Texture* makeTex(int h, std::vector<uint8_t>& b);
static int pfMain(void*) {
    FILE* f = fopen(data_path("images.pak").c_str(), "rb");
    if (!f) return 0;
    for (int h : pfList) {
        if (pfStop) break;
        const ImgInfo* ii = info(h); if (!ii) continue;
        while (!pfStop) { SDL_LockMutex(pfMutex); size_t rb = pfReadyBytes; SDL_UnlockMutex(pfMutex); if (rb < (24u << 20)) break; SDL_Delay(4); }
        std::vector<uint8_t> b = readBlob(f, ii);
        if (b.empty()) continue;
        SDL_LockMutex(pfMutex); pfReadyBytes += b.size(); pfReady.emplace_back(h, std::move(b)); SDL_UnlockMutex(pfMutex);
    }
    fclose(f);
    pfDone = true;
    return 0;
}
static void pfJoin() { if (pfThread) { SDL_WaitThread(pfThread, nullptr); pfThread = nullptr; } }
void pump(size_t maxBytes) {
    if (!pfMutex) return;
    size_t done = 0;
    while (done < maxBytes) {
        std::pair<int, std::vector<uint8_t>> e;
        SDL_LockMutex(pfMutex);
        if (pfReady.empty()) { SDL_UnlockMutex(pfMutex); break; }
        e = std::move(pfReady.front()); pfReady.erase(pfReady.begin()); pfReadyBytes -= e.second.size();
        SDL_UnlockMutex(pfMutex);
        if (!texs.count(e.first)) makeTex(e.first, e.second);
        done += e.second.size();
    }
}
void prefetchAsync(const std::vector<int>& imgs) {
    if (!pfMutex) pfMutex = SDL_CreateMutex();
    pfStop = true; while (pfThread && !pfDone) { pump((size_t)-1); SDL_Delay(1); } pfJoin(); pfStop = false;
    pump((size_t)-1);
    pfList.clear();
    size_t total = texBytes;
    for (int h : imgs) { const ImgInfo* ii = info(h); if (!ii || texs.count(h)) continue; if (total + rawSize(ii) > TEX_BUDGET) break; total += rawSize(ii); pfList.push_back(h); }
    LOG("prefetch %d images\n", (int)pfList.size());
    if (!pfList.empty()) { pfDone = false; pfThread = SDL_CreateThread(pfMain, "prefetch", nullptr); }
}

static SDL_Texture* tex(int h) {
    auto it = texs.find(h);
    if (it != texs.end()) { lru.erase(it->second.it); lru.push_front(h); it->second.it = lru.begin(); return it->second.t; }
    const ImgInfo* ii = info(h); if (!ii) return nullptr;
    std::vector<uint8_t> b = blobOf(h); if (b.empty()) return nullptr;
    return makeTex(h, b);
}
static SDL_Texture* makeTex(int h, std::vector<uint8_t>& b) {
    const ImgInfo* ii = info(h); if (!ii) return nullptr;
    int stride = (ii->tw + 7) & ~7;
    Uint32 fmt = ii->tf == 1 ? SDL_PIXELFORMAT_ABGR8888 : (ii->tf == 2 ? SDL_PIXELFORMAT_RGBA4444 : SDL_PIXELFORMAT_RGB565);
    int bpp = ii->tf == 1 ? 4 : 2;
    SDL_Texture* t = SDL_CreateTexture(ren, fmt, SDL_TEXTUREACCESS_STATIC, stride, ii->th);
    if (!t) { LOG("tex create fail %d: %s\n", h, SDL_GetError()); return nullptr; }
    SDL_UpdateTexture(t, nullptr, b.data(), stride * bpp);
    SDL_SetTextureBlendMode(t, ii->tf == 3 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
    Tex tx; tx.t = t; tx.bytes = (size_t)stride * ii->th * bpp;
    lru.push_front(h); tx.it = lru.begin();
    texs[h] = tx; texBytes += tx.bytes;
    evict();
    return t;
}

bool alphaAt(int h, int px, int py) {
    const ImgInfo* ii = info(h); if (!ii) return false;
    if (px < 0 || py < 0 || px >= ii->w || py >= ii->h) return false;
    if (ii->tf == 3) return true;
    auto it = masks.find(h);
    if (it == masks.end()) {
        if (maskBytes > (24u << 20)) { masks.clear(); maskBytes = 0; }
        maskBytes += (size_t)ii->tw * ii->th;
        std::vector<uint8_t> b = blobOf(h);
        if (getenv("FNAF_PROF")) LOG("mask build img %d %dx%d\n", h, ii->tw, ii->th);
        int stride = (ii->tw + 7) & ~7;
        std::vector<uint8_t> m((size_t)ii->tw * ii->th);
        for (int y = 0; y < ii->th; y++) for (int x = 0; x < ii->tw; x++) {
            uint8_t a;
            if (ii->tf == 1) a = b[((size_t)y * stride + x) * 4 + 3];
            else { uint16_t v = b[((size_t)y * stride + x) * 2] | (b[((size_t)y * stride + x) * 2 + 1] << 8); a = (v & 15) * 17; }
            m[(size_t)y * ii->tw + x] = a;
        }
        it = masks.emplace(h, std::move(m)).first;
    }
    int tx = px * ii->tw / ii->w, ty = py * ii->th / ii->h;
    return it->second[(size_t)ty * ii->tw + tx] > 8;
}

void preload(const std::vector<int>& imgs) {
    if (pfThread) { while (!pfDone) { pump((size_t)-1); SDL_Delay(1); } pfJoin(); pump((size_t)-1); }
    {   // free what the new frame doesn't use, so its own images fit in the budget
        std::unordered_set<int> need(imgs.begin(), imgs.end());
        for (auto it = texs.begin(); it != texs.end();) {
            if (need.count(it->first)) { ++it; continue; }
            SDL_DestroyTexture(it->second.t); texBytes -= it->second.bytes; lru.erase(it->second.it); it = texs.erase(it);
        }
        masks.clear(); maskBytes = 0;
    }
    size_t total = 0;
    for (int h : imgs) { const ImgInfo* ii = info(h); if (ii) total += rawSize(ii); }
    LOG("frame images %d, %.1f MB\n", (int)imgs.size(), total / 1048576.0);
    uint64_t t0 = SDL_GetTicks64();
    size_t loaded = 0;
    for (int h : imgs) {
        const ImgInfo* ii = info(h); if (!ii) continue;
        if (texs.count(h)) continue;
        if (texBytes + rawSize(ii) > TEX_BUDGET) break;
        tex(h); loaded += rawSize(ii);
    }
    LOG("preloaded %.1f MB in %d ms (cache %.1f MB)\n", loaded / 1048576.0, (int)(SDL_GetTicks64() - t0), texBytes / 1048576.0);
}

static SDL_Texture* rt[2] = {nullptr, nullptr};
static int rtCur = -1;
static bool rtFailed = false;
void begin(int bg) {
    rtCur = -1;
    SDL_SetRenderDrawColor(ren, (bg >> 16) & 255, (bg >> 8) & 255, bg & 255, 255);
    SDL_RenderClear(ren);
}
void end() {
    if (rtCur >= 0) {
        SDL_SetRenderTarget(ren, nullptr);
        SDL_RenderSetScale(ren, 1, 1);
        SDL_RenderCopy(ren, rt[rtCur], nullptr, nullptr);
        SDL_RenderSetScale(ren, scx, scy);
        rtCur = -1;
    }
    if (!headSurf) SDL_RenderPresent(ren);
}
// Start capturing the frame into an offscreen texture (call right after begin when a warp will follow)
void beginCapture(int bg) {
    if (rtFailed) return;
    for (int i = 0; i < 2; i++) if (!rt[i]) {
        rt[i] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, SW, SH);
        if (!rt[i]) { rtFailed = true; LOG("render target failed: %s\n", SDL_GetError()); return; }
    }
    rtCur = 0;
    SDL_SetRenderTarget(ren, rt[0]);
    SDL_RenderSetScale(ren, scx, scy);
    SDL_SetRenderDrawColor(ren, (bg >> 16) & 255, (bg >> 8) & 255, bg & 255, 255);
    SDL_RenderClear(ren);
}
// panorama warp (port of panorama_ext_frag.fsh, horizontal direction)
void panorama(float fB) {
    if (rtCur < 0) return;
    int src = rtCur, dst = 1 - rtCur;
    SDL_SetRenderTarget(ren, rt[dst]);
    SDL_RenderSetScale(ren, 1, 1);
    SDL_SetTextureBlendMode(rt[src], SDL_BLENDMODE_NONE);
    const int strip = 4;
    for (int x = 0; x < SW; x += strip) {
        float sx = (x + strip * 0.5f) / SW;
        float fC = 1.0f + sinf(sx * 3.1415f) * fB - fB;
        SDL_Rect s = {x, (int)((1.0f - fC) * 0.5f * SH), strip, std::max(1, (int)(fC * SH))};
        SDL_Rect d = {x, 0, strip, SH};
        SDL_RenderCopy(ren, rt[src], &s, &d);
    }
    SDL_RenderSetScale(ren, scx, scy);
    rtCur = dst;
}

// Whole screen pixels for big pieces, so tiles (and mirrored halves) meet without a gap.
static void snapRect(SDL_FRect& d) {
    const float e = 0.01f;   // keeps the scaled values from landing just under a whole pixel
    float x0 = roundf(d.x * scx), x1 = roundf((d.x + d.w) * scx), y0 = roundf(d.y * scy), y1 = roundf((d.y + d.h) * scy);
    d.x = (x0 + e) / scx; d.w = (x1 - x0 + e) / scx; d.y = (y0 + e) / scy; d.h = (y1 - y0 + e) / scy;
}
void image(int h, float x, float y, float sx, float sy, float angle, int opacity, uint32_t rgb, bool additive) {
    if (opacity <= 0 || sx == 0 || sy == 0) return;
    const ImgInfo* ii = info(h); if (!ii) return;
    SDL_Texture* t = tex(h); if (!t) return;
    float asx = fabsf(sx), asy = fabsf(sy);
    SDL_FRect d; d.w = ii->w * asx; d.h = ii->h * asy;
    float hx = ii->hx * asx, hy = ii->hy * asy;
    int flip = 0;
    if (sx < 0) { flip |= SDL_FLIP_HORIZONTAL; hx = d.w - hx; }
    if (sy < 0) { flip |= SDL_FLIP_VERTICAL; hy = d.h - hy; }
    d.x = x - hx; d.y = y - hy;
    if (angle == 0 && (ii->w >= 96 || ii->h >= 96)) snapRect(d);
    if (angle == 0 && (d.x > AW || d.y > AH || d.x + d.w < 0 || d.y + d.h < 0)) return;
    SDL_Rect s = {0, 0, ii->tw, ii->th};
    SDL_SetTextureAlphaMod(t, (Uint8)std::min(255, opacity));
    SDL_SetTextureColorMod(t, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
    if (additive) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_ADD);
    else SDL_SetTextureBlendMode(t, (ii->tf == 3 && opacity >= 255) ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
    const int quarter = (int)lroundf(angle) % 360;
    if (angle != 0 && fabsf(angle - lroundf(angle)) < 0.01f && quarter % 90 == 0 && (ii->w >= 96 || ii->h >= 96)) {
        // turned by 90 / 180 / 270 (frames are built from four turned corners): place the turned box on whole pixels
        float r = -quarter * (float)M_PI / 180.f, co = roundf(cosf(r)), si = roundf(sinf(r));
        float ax = d.x - x, ay = d.y - y, bx = ax + d.w, by = ay + d.h;
        float X0 = ax * co - ay * si, Y0 = ax * si + ay * co, X1 = bx * co - by * si, Y1 = bx * si + by * co;
        SDL_FRect q = {x + std::min(X0, X1), y + std::min(Y0, Y1), fabsf(X1 - X0), fabsf(Y1 - Y0)};
        if (q.x > AW || q.y > AH || q.x + q.w < 0 || q.y + q.h < 0) return;
        snapRect(q);
        // corners of the picture in order (left top, right top, right bottom, left bottom), turned with it
        SDL_Color col = {(Uint8)((rgb >> 16) & 255), (Uint8)((rgb >> 8) & 255), (Uint8)(rgb & 255), (Uint8)std::min(255, opacity)};
        SDL_SetTextureAlphaMod(t, 255); SDL_SetTextureColorMod(t, 255, 255, 255);
        float px[4] = {q.x, q.x + q.w, q.x + q.w, q.x}, py[4] = {q.y, q.y, q.y + q.h, q.y + q.h};
        int tw, th; SDL_QueryTexture(t, nullptr, nullptr, &tw, &th);
        float u0 = 0.5f / tw, v0 = 0.5f / th, u1 = (ii->tw - 0.5f) / tw, v1 = (ii->th - 0.5f) / th;
        if (flip & SDL_FLIP_HORIZONTAL) std::swap(u0, u1);
        if (flip & SDL_FLIP_VERTICAL) std::swap(v0, v1);
        float tu[4] = {u0, u1, u1, u0}, tv[4] = {v0, v0, v1, v1};
        int k = (((quarter % 360) + 360) % 360) / 90;   // counter-clockwise quarter turns
        SDL_Vertex vx[4]; for (int i = 0; i < 4; i++) { vx[i].position = {px[i], py[i]}; vx[i].color = col; vx[i].tex_coord = {tu[(i + 4 - k) % 4], tv[(i + 4 - k) % 4]}; }
        const int idx[6] = {0, 1, 2, 0, 2, 3};
        SDL_RenderGeometry(ren, t, vx, 4, idx, 6);
    } else if (angle != 0 || flip) {
        SDL_FPoint c = {hx, hy};
        SDL_RenderCopyExF(ren, t, &s, &d, -angle, &c, (SDL_RendererFlip)flip);
    } else SDL_RenderCopyF(ren, t, &s, &d);
}

// draw the top-left w x h part of an image (no hotspot), for tiled backdrops
void imagePart(int h, float x, float y, int w, int hh) {
    const ImgInfo* ii = info(h); if (!ii) return;
    SDL_Texture* t = tex(h); if (!t) return;
    SDL_Rect s = {0, 0, std::max(1, w * ii->tw / std::max(1, ii->w)), std::max(1, hh * ii->th / std::max(1, ii->h))};
    SDL_FRect d = {x, y, (float)w, (float)hh}; snapRect(d);
    SDL_SetTextureAlphaMod(t, 255); SDL_SetTextureColorMod(t, 255, 255, 255);
    SDL_SetTextureBlendMode(t, ii->tf == 3 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
    SDL_RenderCopyF(ren, t, &s, &d);
}
void rect(int x, int y, int w, int h, uint32_t rgb, int opacity) {
    SDL_SetRenderDrawBlendMode(ren, opacity < 255 ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(ren, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, (Uint8)opacity);
    SDL_FRect r = {(float)x, (float)y, (float)w, (float)h};
    SDL_RenderFillRectF(ren, &r);
}

// ---- fonts
struct TTF { std::vector<uint8_t> data; stbtt_fontinfo info; bool ok = false; };
static TTF ttfs[4];   // 0 sans, 1 sans bold, 2 mono, 3 mono bold
static TTF& ttf(int k) {
    static const char* files[4] = {"fonts/DejaVuSans.ttf", "fonts/DejaVuSans-Bold.ttf", "fonts/DejaVuSansMono.ttf", "fonts/DejaVuSansMono-Bold.ttf"};
    TTF& t = ttfs[k];
    if (!t.ok && t.data.empty()) {
        t.data = readFile(font_path(files[k]));
        if (!t.data.empty() && stbtt_InitFont(&t.info, t.data.data(), 0)) t.ok = true;
        else LOG("font load fail %s\n", files[k]);
    }
    return t;
}
static void fontFor(int font, int& k, float& px) {
    int forceSize = 0;
    if (font >= 0x10000) { forceSize = font >> 16; font &= 0xFFFF; if (font == 0xFFFF) font = -1; }
    k = 0; px = font == -1 ? 34.f : 16.f;
    if (fontDefs) {
        auto it = fontDefs->find(font);
        if (it != fontDefs->end()) {
            px = (float)it->second.height;
            bool bold = it->second.weight >= 600;
            std::string f = lower(it->second.face);
            bool mono = f.find("consolas") != std::string::npos || f.find("computers") != std::string::npos || f.find("courier") != std::string::npos;
            k = (mono ? 2 : 0) + (bold ? 1 : 0);
        }
    }
    if (forceSize > 0) px = (float)forceSize;
}
static std::vector<uint32_t> utf8cps(const std::string& s) {
    std::vector<uint32_t> v;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        uint32_t cp; int n;
        if (c < 0x80) { cp = c; n = 1; } else if ((c >> 5) == 6) { cp = c & 31; n = 2; } else if ((c >> 4) == 14) { cp = c & 15; n = 3; } else { cp = c & 7; n = 4; }
        for (int k = 1; k < n && i + k < s.size(); k++) cp = (cp << 6) | (s[i + k] & 63);
        v.push_back(cp); i += n;
    }
    return v;
}
struct Line { std::vector<uint32_t> cps; float w; };
static float advance(TTF& t, float scale, uint32_t cp, uint32_t next) {
    int adv, lsb; stbtt_GetCodepointHMetrics(&t.info, cp, &adv, &lsb);
    float a = adv * scale;
    if (next) a += stbtt_GetCodepointKernAdvance(&t.info, cp, next) * scale;
    return a;
}
static std::vector<Line> layout(TTF& t, float scale, const std::string& s, int maxW) {
    std::vector<Line> lines;
    auto cps = utf8cps(s);
    Line cur; cur.w = 0;
    size_t lastSpace = (size_t)-1; float wAtSpace = 0;
    for (size_t i = 0; i < cps.size(); i++) {
        uint32_t cp = cps[i];
        if (cp == '\r') continue;
        if (cp == '\n') { lines.push_back(cur); cur = Line(); cur.w = 0; lastSpace = (size_t)-1; continue; }
        float a = advance(t, scale, cp, i + 1 < cps.size() ? cps[i + 1] : 0);
        if (maxW > 0 && cur.w + a > maxW && !cur.cps.empty()) {
            if (lastSpace != (size_t)-1 && lastSpace < cur.cps.size()) {
                Line nl; nl.cps.assign(cur.cps.begin() + lastSpace + 1, cur.cps.end());
                nl.w = cur.w - wAtSpace;
                cur.cps.resize(lastSpace); cur.w = wAtSpace - advance(t, scale, ' ', 0);
                lines.push_back(cur); cur = nl;
            } else { lines.push_back(cur); cur = Line(); cur.w = 0; }
            lastSpace = (size_t)-1;
        }
        if (cp == ' ') { lastSpace = cur.cps.size(); wAtSpace = cur.w + a; }
        cur.cps.push_back(cp); cur.w += a;
    }
    lines.push_back(cur);
    return lines;
}
struct TextTex { SDL_Texture* t; int w, h; uint64_t used; };
static std::unordered_map<std::string, TextTex> textCache;
static uint64_t textClock = 0;

static void renderLines(TTF& t, float px, std::vector<Line>& lines, std::vector<uint8_t>& buf, int W, int H, int flags, int lineH, float asc) {
    float scale = stbtt_ScaleForMappingEmToPixels(&t.info, px);
    int totalH = (int)lines.size() * lineH;
    int y0 = 0;
    if (flags & 4) y0 = (H - totalH) / 2; else if (flags & 8) y0 = H - totalH;
    for (size_t li = 0; li < lines.size(); li++) {
        Line& L = lines[li];
        float x = 0;
        if (flags & 1) x = (W - L.w) / 2; else if (flags & 2) x = W - L.w;
        int base = y0 + (int)(li * lineH + asc);
        for (size_t i = 0; i < L.cps.size(); i++) {
            uint32_t cp = L.cps[i];
            int x0, yy0, x1, yy1;
            stbtt_GetCodepointBitmapBox(&t.info, cp, scale, scale, &x0, &yy0, &x1, &yy1);
            int gw = x1 - x0, gh = yy1 - yy0;
            if (gw > 0 && gh > 0) {
                std::vector<uint8_t> g((size_t)gw * gh);
                stbtt_MakeCodepointBitmap(&t.info, g.data(), gw, gh, gw, scale, scale, cp);
                int ox = (int)lroundf(x) + x0, oy = base + yy0;
                for (int yy = 0; yy < gh; yy++) for (int xx = 0; xx < gw; xx++) {
                    int X = ox + xx, Y = oy + yy;
                    if (X < 0 || Y < 0 || X >= W || Y >= H) continue;
                    uint8_t& d = buf[(size_t)Y * W + X];
                    d = std::max(d, g[(size_t)yy * gw + xx]);
                }
            }
            x += advance(t, scale, cp, i + 1 < L.cps.size() ? L.cps[i + 1] : 0);
        }
    }
}

void measureSized(int size, bool bold, const std::string& s, int maxW, int& w, int& h) {
    TTF& t = ttf(bold ? 1 : 0); w = h = 0; if (!t.ok) return;
    float scale = stbtt_ScaleForMappingEmToPixels(&t.info, (float)size);
    auto lines = layout(t, scale, s, maxW);
    int asc, desc, gap; stbtt_GetFontVMetrics(&t.info, &asc, &desc, &gap);
    int lineH = (int)ceilf((asc - desc + gap) * scale);
    float mw = 0; for (auto& l : lines) mw = std::max(mw, l.w);
    w = (int)ceilf(mw); h = lineH * (int)lines.size();
}
void measure(int font, const std::string& s, int& w, int& h) {
    int k; float px; fontFor(font, k, px);
    measureSized((int)px, k & 1, s, 0, w, h);
}

void text(int font, const std::string& s, int x, int y, int w, int h, uint32_t rgb, int flags, int opacity) {
    if (s.empty() || opacity <= 0) return;
    int k; float px; fontFor(font, k, px);
    TTF& t = ttf(k); if (!t.ok) return;
    if (w <= 0) w = 2048; if (h <= 0) h = (int)px * 2;
    char keyb[64]; snprintf(keyb, sizeof keyb, "%d|%d|%d|%d|", font, w, h, flags);
    std::string key = keyb + s;
    auto it = textCache.find(key);
    if (it == textCache.end()) {
        if (textCache.size() > 96) {
            auto oldest = textCache.begin();
            for (auto i2 = textCache.begin(); i2 != textCache.end(); ++i2) if (i2->second.used < oldest->second.used) oldest = i2;
            SDL_DestroyTexture(oldest->second.t); textCache.erase(oldest);
        }
        float scale = stbtt_ScaleForMappingEmToPixels(&t.info, px);
        int asc, desc, gap; stbtt_GetFontVMetrics(&t.info, &asc, &desc, &gap);
        int lineH = (int)ceilf((asc - desc + gap) * scale);
        auto lines = layout(t, scale, s, w);
        const float px0 = px;   // the stand-in fonts are a bit wider than the originals: shrink text that no longer fits its box
        while (lines.size() > 1 && (int)lines.size() * lineH > h + lineH / 4 && px > px0 * 0.7f) {
            px *= 0.96f; scale = stbtt_ScaleForMappingEmToPixels(&t.info, px);
            lineH = (int)ceilf((asc - desc + gap) * scale); lines = layout(t, scale, s, w);
        }
        std::vector<uint8_t> a((size_t)w * h, 0);
        renderLines(t, px, lines, a, w, h, flags, lineH, asc * scale);
        std::vector<uint32_t> rgba((size_t)w * h);
        for (size_t i = 0; i < a.size(); i++) rgba[i] = 0x00FFFFFFu | ((uint32_t)a[i] << 24);
        SDL_Texture* tt = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!tt) return;
        SDL_UpdateTexture(tt, nullptr, rgba.data(), w * 4);
        SDL_SetTextureBlendMode(tt, SDL_BLENDMODE_BLEND);
        it = textCache.emplace(key, TextTex{tt, w, h, 0}).first;
    }
    it->second.used = ++textClock;
    SDL_SetTextureColorMod(it->second.t, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
    SDL_SetTextureAlphaMod(it->second.t, (Uint8)opacity);
    SDL_FRect d = {(float)x, (float)y, (float)it->second.w, (float)it->second.h};
    SDL_RenderCopyF(ren, it->second.t, nullptr, &d);
}

void screenshot(const char* path) {
    int w = SW, h = SH;
    std::vector<uint8_t> px((size_t)w * h * 4);
    SDL_RenderSetScale(ren, 1, 1);
    SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ABGR8888, px.data(), w * 4);
    SDL_RenderSetScale(ren, scx, scy);
    stbi_write_png(path, w, h, 4, px.data(), w * 4);
}
void setPerspective(bool, float) {}
// Perspective object warps (ports of panorama_ext_frag.fsh / perspective_ext_frag.fsh), over the whole screen
void warp(int effect, int dir, float a, float b) {
    if (rtCur < 0) return;
    int src = rtCur, dst = 1 - rtCur;
    SDL_SetRenderTarget(ren, rt[dst]);
    SDL_RenderSetScale(ren, 1, 1);
    SDL_SetTextureBlendMode(rt[src], SDL_BLENDMODE_NONE);
    const int strip = 4;
    auto f = [&](float t) { return effect == 0 ? 1.0f + sinf(t * 3.1415f) * b - b : (dir == 0 ? a - (a - b) * t : a - (a - b) * (1.0f - t)); };
    if (dir == 0) {
        for (int x = 0; x < SW; x += strip) {
            float fC = f((x + strip * 0.5f) / SW);
            SDL_Rect s = {x, (int)((1.0f - fC) * 0.5f * SH), strip, std::max(1, (int)(fC * SH))};
            SDL_Rect d = {x, 0, strip, SH};
            SDL_RenderCopy(ren, rt[src], &s, &d);
        }
    } else {
        for (int y = 0; y < SH; y += strip) {
            float fC = f((y + strip * 0.5f) / SH);
            SDL_Rect s = {(int)((1.0f - fC) * 0.5f * SW), y, std::max(1, (int)(fC * SW)), strip};
            SDL_Rect d = {0, y, SW, strip};
            SDL_RenderCopy(ren, rt[src], &s, &d);
        }
    }
    SDL_RenderSetScale(ren, scx, scy);
    rtCur = dst;
}
}  // namespace gfx

// ------------------------------------------------------------ audio
namespace snd {
static SDL_AudioDeviceID dev = 0;
#ifdef __vita__
static SDL_mutex* amx = nullptr;   // the Vita build drives its own audio port (see init)
#define AUD_LOCK() SDL_LockMutex(amx)
#define AUD_UNLOCK() SDL_UnlockMutex(amx)
#else
#define AUD_LOCK() SDL_LockAudioDevice(dev)
#define AUD_UNLOCK() SDL_UnlockAudioDevice(dev)
#endif
static const int NCH = 48;
static const int OUT_RATE = 44100;
struct Sample { std::vector<uint8_t> ogg; int rate = 0, channels = 0, lengthMs = 0; bool ok = false, probed = false; uint64_t used = 0; };
static size_t sampleBytes = 0, SAMPLE_BUDGET = 32u << 20;   // decoded on the fly; keep the compressed files cached
static uint64_t sampleClock = 0;
static std::vector<Sample> samples;
struct Chan {
    int sound = -1; stb_vorbis* v = nullptr; int loops = 1; int vol = 100; bool paused = false;
    int rate = 44100, nch = 1; short buf[4096]; int bufN = 0, bufPos = 0; uint32_t frac = 0; int64_t played = 0; int pan = 0;
    bool active() const { return v != nullptr; }
};
static Chan ch[NCH];
static int mainVol = 100;
static std::vector<int> pendingStops;

static void closeChan(Chan& c) { if (c.v) { stb_vorbis_close(c.v); c.v = nullptr; } c.sound = -1; c.bufN = c.bufPos = 0; }

static bool refill(Chan& c) {
    int n = stb_vorbis_get_samples_short_interleaved(c.v, c.nch, c.buf, 4096);
    if (n <= 0) {
        if (c.loops == 0 || c.loops > 1) {
            if (c.loops > 1) c.loops--;
            stb_vorbis_seek_start(c.v);
            n = stb_vorbis_get_samples_short_interleaved(c.v, c.nch, c.buf, 4096);
            if (n <= 0) return false;
            c.played = 0;
        } else return false;
    }
    c.bufN = n; c.bufPos = 0;
    return true;
}

static void mix(void*, Uint8* stream, int len) {
    int frames = len / 4;
    static std::vector<int> acc; acc.assign(frames * 2, 0);
    for (int i = 0; i < NCH; i++) {
        Chan& c = ch[i];
        if (!c.v || c.paused) continue;
        int vol = c.vol * mainVol / 100;
        uint32_t step = (uint32_t)(((uint64_t)c.rate << 16) / OUT_RATE);
        bool alive = true;
        for (int f = 0; f < frames; f++) {
            if (c.bufPos >= c.bufN) { if (!refill(c)) { alive = false; break; } }
            int l, r;
            if (c.nch >= 2) { l = c.buf[c.bufPos * 2]; r = c.buf[c.bufPos * 2 + 1]; }
            else { l = r = c.buf[c.bufPos]; }
            int vl = vol, vr = vol;
            if (c.pan < 0) vr = vol * (100 + c.pan) / 100; else if (c.pan > 0) vl = vol * (100 - c.pan) / 100;
            acc[f * 2] += l * vl / 100; acc[f * 2 + 1] += r * vr / 100;
            c.frac += step;
            int adv = c.frac >> 16; c.frac &= 0xFFFF;
            c.bufPos += adv; c.played += adv;
        }
        if (!alive) closeChan(c);
    }
    int16_t* out = (int16_t*)stream;
    for (int i = 0; i < frames * 2; i++) { int v = acc[i]; out[i] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v)); }
}

static void loadSamples();
#ifdef __vita__
static int vitaPort = -1;
static int audioThread(SceSize, void*) {
    static int16_t buf[2][1024 * 2];
    int k = 0;
    for (;;) {
        AUD_LOCK(); mix(nullptr, (Uint8*)buf[k], (int)sizeof(buf[k])); AUD_UNLOCK();
        sceAudioOutOutput(vitaPort, buf[k]);   // blocks until the port takes the buffer
        k ^= 1;
    }
    return 0;
}
#endif
bool init() {
#ifdef __vita__
    amx = SDL_CreateMutex();
    vitaPort = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, 1024, OUT_RATE, SCE_AUDIO_OUT_MODE_STEREO);
    if (vitaPort < 0) LOG("audio port open failed: %x\n", vitaPort);
    else {
        int vol[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
        sceAudioOutSetVolume(vitaPort, (SceAudioOutChannelFlag)(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH), vol);
    }
    loadSamples();
    if (vitaPort >= 0) {
        SceUID th = sceKernelCreateThread("fnaf_audio", audioThread, 0x10000100 - 10, 0x10000, 0, 0, nullptr);
        if (th >= 0) sceKernelStartThread(th, 0, nullptr); else LOG("audio thread failed: %x\n", th);
    }
    return true;
#endif
    SDL_AudioSpec want = {}, have = {};
    want.freq = OUT_RATE; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024; want.callback = mix;
    dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!dev) { LOG("audio open failed: %s\n", SDL_GetError()); }
    loadSamples();
    if (dev) SDL_PauseAudioDevice(dev, 0);
    return true;
}
void initSilent() { loadSamples(); }
void advance(int ms) {
    int frames = OUT_RATE * ms / 1000;
    std::vector<uint8_t> tmp(frames * 4);
    mix(nullptr, tmp.data(), (int)tmp.size());
}
static void loadSamples() { samples.resize(gApp ? std::max<size_t>(gApp->sounds.size(), 1) : 1024); }
static bool inUse(int s) { for (auto& c : ch) if (c.sound == s && c.v) return true; return false; }
// load a sound file on first use; drop the least recently used ones over the budget (never one that is playing)
static bool ensureSample(int i) {
    if (i < 0) return false;
    if (i >= (int)samples.size()) samples.resize(i + 1);
    Sample& S = samples[i];
    S.used = ++sampleClock;
    if (!S.ogg.empty()) return S.ok;
    if (S.probed && !S.ok) return false;
    char n[64]; snprintf(n, sizeof n, "snd/s%04d.ogg", i);
    std::vector<uint8_t> data = readFile(data_path(n));
    S.probed = true;
    if (data.empty()) return false;
    int err; stb_vorbis* v = stb_vorbis_open_memory(data.data(), (int)data.size(), &err, nullptr);
    if (!v) return false;
    stb_vorbis_info inf = stb_vorbis_get_info(v);
    S.rate = inf.sample_rate; S.channels = inf.channels; S.ok = true;
    S.lengthMs = (int)((int64_t)stb_vorbis_stream_length_in_samples(v) * 1000 / std::max(1, S.rate));
    stb_vorbis_close(v);
    sampleBytes += data.size();
    while (sampleBytes > SAMPLE_BUDGET) {
        int best = -1; uint64_t bu = UINT64_MAX;
        for (size_t k = 0; k < samples.size(); k++)
            if ((int)k != i && !samples[k].ogg.empty() && samples[k].used < bu && !inUse((int)k)) { bu = samples[k].used; best = (int)k; }
        if (best < 0) break;
        sampleBytes -= samples[best].ogg.size(); std::vector<uint8_t>().swap(samples[best].ogg);
    }
    S.ogg = std::move(data);
    return true;
}
void shutdown() { if (dev) SDL_CloseAudioDevice(dev); }

void play(int sound, int channel, int loops, int volume) {
    if (!ensureSample(sound)) { LOG("missing sound %d\n", sound); return; }   // file read outside the audio lock
    AUD_LOCK();
    if (channel < 0 || channel >= 32) {
        channel = -1;
        for (int i = 32; i < NCH; i++) if (!ch[i].v) { channel = i; break; }
        if (channel < 0) channel = 32;
        ch[channel].vol = 100;
    }
    Chan& c = ch[channel];
    closeChan(c);
    int err;
    c.v = stb_vorbis_open_memory(samples[sound].ogg.data(), (int)samples[sound].ogg.size(), &err, nullptr);
    if (c.v) {
        c.sound = sound; c.loops = loops; c.paused = false; c.rate = samples[sound].rate; c.nch = samples[sound].channels;
        c.frac = 0; c.played = 0; c.bufN = c.bufPos = 0; c.pan = 0;
        if (volume >= 0) c.vol = volume;
    }
    AUD_UNLOCK();
}
void stopSound(int sound) { AUD_LOCK(); for (auto& c : ch) if (c.sound == sound) closeChan(c); AUD_UNLOCK(); }
void stopChannel(int i) { if (i < 0 || i >= NCH) return; AUD_LOCK(); closeChan(ch[i]); AUD_UNLOCK(); }
void stopAll() { AUD_LOCK(); for (auto& c : ch) closeChan(c); AUD_UNLOCK(); }
void setChannelVolume(int i, int v) { if (i < 0 || i >= NCH) return; ch[i].vol = std::max(0, std::min(100, v)); }
void setMainVolume(int v) { mainVol = std::max(0, std::min(100, v)); }
bool channelPlaying(int i) { if (i < 0 || i >= NCH) return false; return ch[i].v != nullptr && !ch[i].paused; }
bool channelPaused(int i) { if (i < 0 || i >= NCH) return false; return ch[i].v != nullptr && ch[i].paused; }
void pauseChannel(int i, bool p) { if (i < 0 || i >= NCH) return; ch[i].paused = p; }
void pauseAll(bool p) { for (auto& c : ch) c.paused = p; }
int channelPos(int i) { if (i < 0 || i >= NCH || !ch[i].v) return 0; return (int)(ch[i].played * 1000 / std::max(1, ch[i].rate)); }
int channelSound(int i) { if (i < 0 || i >= NCH) return -1; return ch[i].sound; }
bool soundPlaying(int s) { for (auto& c : ch) if (c.sound == s && c.v) return true; return false; }
int soundPos(int s) { for (auto& c : ch) if (c.sound == s && c.v) return (int)(c.played * 1000 / std::max(1, c.rate)); return 0; }
int channelVolume(int i) { if (i < 0 || i >= NCH) return 0; return ch[i].vol; }
int channelDuration(int i) { if (i < 0 || i >= NCH || ch[i].sound < 0 || ch[i].sound >= (int)samples.size()) return 0; return samples[ch[i].sound].lengthMs; }
int mainVolume() { return mainVol; }
void setChannelPan(int i, int p) { if (i < 0 || i >= NCH) return; ch[i].pan = std::max(-100, std::min(100, p)); }
}  // namespace snd

// ------------------------------------------------------------ input
namespace plat {
static std::vector<Touch> tch;
static std::vector<int> newT, endT;
static int mx = 0, my = 0; static bool mdown = false, mclick = false, quitReq = false;
static bool vk[256];
static SDL_GameController* pad = nullptr;
struct PadState; extern float curX, curY; extern bool cursorMode;
struct PadState { bool up = 0, down = 0, left = 0, right = 0, cross = 0, circle = 0, square = 0, triangle = 0, l1 = 0, r1 = 0, start = 0, select = 0; float lx = 0, ly = 0; };
PadState pad_, prevPad;
float curX = 512, curY = 384; bool cursorMode = false;
static int AW = 1024, AH = 768;
const std::vector<Touch>& touches() { return tch; }
std::vector<int>& newTouches() { return newT; }
std::vector<int>& endedTouches() { return endT; }
int mouseX() { return mx; }
int mouseY() { return my; }
bool mouseDown() { return mdown; }
bool mouseClicked() { bool c = mclick; return c; }
bool keyDown(int k) { return k >= 0 && k < 256 && vk[k]; }
bool keyPressed(int k) { return false; }
bool quitRequested() { return quitReq; }
void vibrate(int) {}

std::map<int, std::pair<float, float>> lastPos;
static void touchDown(int id, float x, float y) {
    for (auto& t : tch) if (t.id == id) return;
    lastPos[id] = {x, y};
    tch.push_back({id, x, y, true}); newT.push_back(id);
    if (tch.size() == 1) { mx = (int)x; my = (int)y; mdown = true; mclick = true; }
}
static void touchMove(int id, float x, float y) {
    lastPos[id] = {x, y};
    for (size_t i = 0; i < tch.size(); i++) if (tch[i].id == id) { tch[i].x = x; tch[i].y = y; if (i == 0) { mx = (int)x; my = (int)y; } }
}
static void touchUp(int id) {
    for (size_t i = 0; i < tch.size(); i++) if (tch[i].id == id) {
        tch.erase(tch.begin() + i); endT.push_back(id);
        if (i == 0) mdown = !tch.empty();
        break;
    }
}

// scripted input for headless testing: lines "ms tap x y" / "ms down x y" / "ms up" / "ms key vk 0/1" / "ms shot file"
struct ScriptEv { int t; std::string cmd; int a, b; std::string s; };
static std::vector<ScriptEv> script; static int scriptGoto = -1;   // test scripts: jump to a frame
static size_t scriptPos = 0;
void loadScript(const char* p) {
    FILE* f = fopen(p, "r"); if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        ScriptEv e{}; char cmd[32] = {0}, s[256] = {0};
        int n = sscanf(line, "%d %31s %255s", &e.t, cmd, s);
        if (n < 2) continue;
        e.cmd = cmd; e.s = s;
        sscanf(line, "%*d %*s %d %d", &e.a, &e.b);
        script.push_back(e);
    }
    fclose(f);
}
bool scriptStep(int64_t tms, bool& wantShot, std::string& shotName) {
    while (scriptPos < script.size() && script[scriptPos].t <= tms) {
        ScriptEv& e = script[scriptPos++];
        if (e.cmd == "tap") { touchDown(9000 + (int)scriptPos, (float)e.a, (float)e.b); touchUp(9000 + (int)scriptPos); }
        else if (e.cmd == "down") touchDown(1, (float)e.a, (float)e.b);
        else if (e.cmd == "move") touchMove(1, (float)e.a, (float)e.b);
        else if (e.cmd == "up") touchUp(1);
        else if (e.cmd == "key") { if (e.a >= 0 && e.a < 256) vk[e.a] = e.b != 0; }
        else if (e.cmd == "shot") { wantShot = true; shotName = e.s; }
        else if (e.cmd == "dump") { wantShot = true; shotName = "DUMP"; }
        else if (e.cmd == "goto") scriptGoto = e.a;
        else if (e.cmd == "quit") quitReq = true;
        else if (e.cmd == "stick") { pad_.lx = e.a / 100.f; pad_.ly = e.b / 100.f; }
        else if (e.cmd == "pad") {
            bool* f[] = {&pad_.up, &pad_.down, &pad_.left, &pad_.right, &pad_.cross, &pad_.circle, &pad_.square, &pad_.triangle};
            if (e.a >= 0 && e.a < 8) *f[e.a] = e.b != 0;
        }
    }
    return scriptPos >= script.size();
}

void pollInput() {
    mclick = false;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_QUIT: quitReq = true; break;
            case SDL_FINGERDOWN:
#ifdef __vita__
                break;   // read directly with sceTouchPeek
#endif
                touchDown((int)ev.tfinger.fingerId, ev.tfinger.x * AW, ev.tfinger.y * AH); cursorMode = false; break;
            case SDL_FINGERMOTION:
#ifdef __vita__
                break;
#endif
                touchMove((int)ev.tfinger.fingerId, ev.tfinger.x * AW, ev.tfinger.y * AH); break;
            case SDL_FINGERUP:
#ifdef __vita__
                break;
#endif
                touchUp((int)ev.tfinger.fingerId); break;
#ifndef __vita__
            case SDL_MOUSEBUTTONDOWN: if (ev.button.which != SDL_TOUCH_MOUSEID) touchDown(-1, ev.button.x * (float)AW / 960, ev.button.y * (float)AH / 544); break;
            case SDL_MOUSEMOTION: if (ev.motion.which != SDL_TOUCH_MOUSEID) touchMove(-1, ev.motion.x * (float)AW / 960, ev.motion.y * (float)AH / 544); break;
            case SDL_MOUSEBUTTONUP: if (ev.button.which != SDL_TOUCH_MOUSEID) touchUp(-1); break;
            case SDL_KEYDOWN: case SDL_KEYUP: {
                bool d = ev.type == SDL_KEYDOWN; SDL_Keycode k = ev.key.keysym.sym;
                int v = -1;
                if (k >= 'a' && k <= 'z') v = k - 32; else if (k == SDLK_RETURN) v = 13; else if (k == SDLK_ESCAPE) v = 27;
                else if (k == SDLK_UP) v = 38; else if (k == SDLK_DOWN) v = 40; else if (k == SDLK_LEFT) v = 37; else if (k == SDLK_RIGHT) v = 39; else if (k == SDLK_DELETE) v = 46;
                if (v >= 0) vk[v] = d;
                break;
            }
#endif
            case SDL_CONTROLLERDEVICEADDED: if (!pad) pad = SDL_GameControllerOpen(ev.cdevice.which); break;
            default: break;
        }
    }
    bool havePad = false; PadState n; int lx = 0, ly = 0, rx = 0, ry = 0;
#ifdef __vita__
    {   // read the buttons, sticks and front touch panel straight from the system, not through SDL
        SceCtrlData c; memset(&c, 0, sizeof(c));
        if (sceCtrlPeekBufferPositive(0, &c, 1) >= 0) {
            auto ax = [](int v) { int d = (v - 128) * 256; if (d > 32767) d = 32767; if (d < -32768) d = -32768; return abs(d) < 5000 ? 0 : d; };
            lx = ax(c.lx); ly = ax(c.ly); rx = ax(c.rx); ry = ax(c.ry);
            unsigned bt = c.buttons;
            n.up = (bt & SCE_CTRL_UP); n.down = (bt & SCE_CTRL_DOWN);
            n.left = (bt & SCE_CTRL_LEFT); n.right = (bt & SCE_CTRL_RIGHT);
            n.cross = bt & SCE_CTRL_CROSS; n.circle = bt & SCE_CTRL_CIRCLE;
            n.square = bt & SCE_CTRL_SQUARE; n.triangle = bt & SCE_CTRL_TRIANGLE;
            n.l1 = bt & SCE_CTRL_LTRIGGER; n.r1 = bt & SCE_CTRL_RTRIGGER;
            n.start = bt & SCE_CTRL_START; n.select = bt & SCE_CTRL_SELECT;
            havePad = true;
        }
        // Touch: every start and end of a finger goes through a queue and is handed to the game one per frame, and a
        // tap is kept down for at least two frames. When the Vita runs under 60 fps a quick tap, or one finger lifting as
        // another lands, would otherwise fall inside one game frame and the game's touch events would miss it.
        SceTouchData td; memset(&td, 0, sizeof(td));
        struct TEv { bool down; int id; float x, y; };
        static std::vector<int> prevIds;          // ids seen on the panel last poll
        static std::deque<TEv> q;                 // pending starts / ends
        static std::map<int, int> downAt;         // id -> frame it was given to the game
        static std::map<int, std::pair<float, float>> lastXY;
        static int frameNo = 0; frameNo++;
        std::vector<int> cur;
        if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1) >= 0) {
            for (unsigned i = 0; i < td.reportNum && i < 6; i++) {
                int id = 1000 + td.report[i].id;
                float x = td.report[i].x * (float)AW / 1920.f, y = td.report[i].y * (float)AH / 1088.f;
                cur.push_back(id); lastXY[id] = {x, y};
                if (std::find(prevIds.begin(), prevIds.end(), id) == prevIds.end()) q.push_back({true, id, x, y});
                else if (downAt.count(id)) touchMove(id, x, y);
            }
        }
        for (int id : prevIds) if (std::find(cur.begin(), cur.end(), id) == cur.end()) q.push_back({false, id, 0, 0});
        prevIds = cur;
        if (!q.empty()) {
            TEv e = q.front();
            if (e.down) {
                auto xy = lastXY.count(e.id) ? lastXY[e.id] : std::make_pair(e.x, e.y);
                touchDown(e.id, xy.first, xy.second); downAt[e.id] = frameNo; cursorMode = false; q.pop_front();
            } else if (!downAt.count(e.id)) { q.pop_front(); }
            else if (frameNo - downAt[e.id] >= 2) { touchUp(e.id); downAt.erase(e.id); lastXY.erase(e.id); q.pop_front(); }
        }
    }
#else
    if (pad) {
        auto B = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(pad, b) != 0; };
        lx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX); ly = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        rx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX); ry = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
        n.up = B(SDL_CONTROLLER_BUTTON_DPAD_UP); n.down = B(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
        n.left = B(SDL_CONTROLLER_BUTTON_DPAD_LEFT); n.right = B(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
        n.cross = B(SDL_CONTROLLER_BUTTON_A); n.circle = B(SDL_CONTROLLER_BUTTON_B);
        n.square = B(SDL_CONTROLLER_BUTTON_X); n.triangle = B(SDL_CONTROLLER_BUTTON_Y);
        n.l1 = B(SDL_CONTROLLER_BUTTON_LEFTSHOULDER); n.r1 = B(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
        n.start = B(SDL_CONTROLLER_BUTTON_START); n.select = B(SDL_CONTROLLER_BUTTON_BACK);
        havePad = true;
    }
#endif
    if (havePad) {
        n.lx = lx / 32768.f; n.ly = ly / 32768.f;
        prevPad = pad_; pad_ = n;
        // right stick moves a virtual cursor; R1 taps at it
        if (abs(rx) > 8000 || abs(ry) > 8000) {
            cursorMode = true;
            curX += rx / 32768.f * 14.f; curY += ry / 32768.f * 14.f;
            curX = std::max(0.f, std::min((float)AW - 1, curX)); curY = std::max(0.f, std::min((float)AH - 1, curY));
            touchMove(-7, curX, curY);
            if (tch.empty() || tch[0].id == -7) { mx = (int)curX; my = (int)curY; }
        }
        if (n.r1 && !prevPad.r1) { cursorMode = true; touchDown(-7, curX, curY); }
        if (!n.r1 && prevPad.r1) touchUp(-7);
    }
}
void tapAt(int id, float x, float y) { touchDown(id, x, y); touchUp(id); }
void holdAt(int id, float x, float y, bool on) {
    bool has = false; for (auto& t : tch) if (t.id == id) has = true;
    if (on && !has) touchDown(id, x, y);
    else if (on) touchMove(id, x, y);
    else if (!on && has) touchUp(id);
}
bool cursorVisible() { return cursorMode; }
int cursorX() { return (int)curX; }
int cursorY() { return (int)curY; }
}  // namespace plat
namespace snd { void initSilent(); void advance(int ms); }
namespace plat { void loadScript(const char*); bool scriptStep(int64_t, bool&, std::string&); bool cursorVisible(); int cursorX(); int cursorY(); }

// ------------------------------------------------------------ button shortcuts
static Obj* findObj(Run* rh, const char* name, bool needVisible);
static int pendUp = 0; static int pendTap = 0; static float pendX = 0, pendY = 0;
static void panelCursorAfterStep(Run*) {}
static Obj* findObj(Run* rh, const char* name, bool needVisible) {
    for (Obj* o : rh->objects) if (!o->dead && o->def->name == name && (!needVisible || (o->visible && o->shown && o->blend < 250))) return o;
    return nullptr;
}
// where an object is on the screen, with its layer's scrolling
static void objScreenBox(Run* rh, Obj* o, float& x1, float& y1, float& x2, float& y2) {
    int a, b, c, d; rh->bboxRaw(o, a, b, c, d);
    float ox = (float)rh->winX, oy = (float)rh->winY;
    if (!(o->def->oeFlags & 2048) && o->layer >= 0 && o->layer < (int)rh->fr->layers.size()) {
        LayerDef& ld = rh->fr->layers[o->layer];
        ox = (ld.options & 1) ? rh->winX * ld.xCoef : (float)rh->winX; oy = (ld.options & 2) ? rh->winY * ld.yCoef : (float)rh->winY;
    }
    x1 = a - ox; x2 = c - ox; y1 = b - oy; y2 = d - oy;
}
static bool objScreenCenter(Run* rh, Obj* o, float& x, float& y) {
    float x1, y1, x2, y2; objScreenBox(rh, o, x1, y1, x2, y2);
    x = (x1 + x2) / 2.f; y = (y1 + y2) / 2.f;
    return x >= 0 && x < rh->app->w && y >= 0 && y < rh->app->h;
}
static bool tapObj(Run* rh, Obj* o) { float x, y; if (!o || !objScreenCenter(rh, o, x, y)) return false; plat::holdAt(-12, x, y, true); pendUp = 4; return true; }

// ------------------------------------------------------------ button navigation
// Every screen is built for touch. The objects that can be tapped are read from the screen's own events ("touch / click on
// object"), so the D-pad can walk between them, X taps the selected one and O taps the screen's back button.
static bool gNavOn = false;                       // the selection frame is visible (buttons were used last)
static float gNavBox[4]; static bool gNavBoxOk = false;
struct NavItem { Obj* o; float x1, y1, x2, y2, cx, cy; };
static std::vector<short> navOis(Run* rh) {
    std::vector<short> v;
    for (auto& g : rh->fr->groups) for (auto& c : g.c) {
        int num = (short)(c.code >> 16), ty = (short)(c.code & 0xFFFF); short oi = -1; bool ok = false;
        if (c.neg()) continue;
        if (ty == -6 && num == -7) { if (c.p.size() > 1) { oi = c.p[1].oi; ok = true; } }
        else if (ty >= 32 && (num == -87 || num == -88)) { if (!c.p.empty()) { oi = c.p.back().oi; ok = true; } }
        if (ok && std::find(v.begin(), v.end(), oi) == v.end()) v.push_back(oi);
    }
    return v;
}
static bool layerShown(Run* rh, Obj* o) { return rh->layerOn(o); }
static bool navUsable(Run* rh, Obj* o, NavItem& it) {
    if (o->dead || !o->shown || !layerShown(rh, o)) return false;
    const std::string& n = o->def->name;
    if (n.find("vjoy_") == 0 || n.find("fade") != std::string::npos || n.find("textVersion") == 0 || n == "honk" || n.find("make a") == 0 || n.find("locked") == 0) return false;
    bool zone = n.find("Touchzone") != std::string::npos || n.find("HitBox") != std::string::npos;
    if (!zone && !o->visible && n.size() > 7 && n.compare(n.size() - 7, 7, ".Active") == 0) {   // an invisible button with a drawn twin
        Obj* tw = findObj(rh, (n.substr(0, n.size() - 7) + "Sprite.Active").c_str(), true);
        if (tw && layerShown(rh, tw)) zone = true;
    }
    if (!zone && (!o->visible || o->blend >= 250)) return false;
    float a, b, c, d; objScreenBox(rh, o, a, b, c, d);
    float W = rh->app->w, H = rh->app->h;
    if (c - a < 12 || d - b < 12 || (c - a) * (float)(d - b) > W * H * 0.5f) return false;
    it.o = o; it.x1 = std::max(0.f, (float)a); it.y1 = std::max(0.f, (float)b); it.x2 = std::min(W, (float)c); it.y2 = std::min(H, (float)d);
    it.cx = (it.x1 + it.x2) / 2; it.cy = (it.y1 + it.y2) / 2;
    return it.x2 - it.x1 > 10 && it.y2 - it.y1 > 10;
}
static std::vector<NavItem> navItems(Run* rh, const std::vector<short>& ois) {
    std::vector<NavItem> v;
    for (short oi : ois) {
        std::vector<OIL*> ls; rh->collectOils(oi, ls);
        for (OIL* l : ls) for (Obj* o : l->objs) {
            NavItem it; if (!navUsable(rh, o, it)) continue;
            bool dup = false;
            for (auto& e : v) if (e.o == o || (fabsf(e.cx - it.cx) < 24 && fabsf(e.cy - it.cy) < 24)) { dup = true; break; }
            if (!dup) v.push_back(it);
        }
    }
    return v;
}
static void drawNav() {
    if (!gNavOn || !gNavBoxOk) return;
    const int t = 7, m = 8; int x1 = std::max(2, (int)gNavBox[0] - m), y1 = std::max(2, (int)gNavBox[1] - m), x2 = std::min(gApp->w - 2, (int)gNavBox[2] + m), y2 = std::min(gApp->h - 2, (int)gNavBox[3] + m);
    int op = 215 + (int)(40 * sinf(SDL_GetTicks() / 180.f));
    auto box = [&](int g, uint32_t c, int o) {
        gfx::rect(x1 - g, y1 - g, x2 - x1 + 2 * g, t, c, o); gfx::rect(x1 - g, y2 + g - t, x2 - x1 + 2 * g, t, c, o);
        gfx::rect(x1 - g, y1 - g + t, t, y2 - y1 + 2 * g - 2 * t, c, o); gfx::rect(x2 + g - t, y1 - g + t, t, y2 - y1 + 2 * g - 2 * t, c, o);
    };
    box(3, 0x000000, 120); box(0, 0xFFD23C, op);
}
static void controlButtons(Run* rh) {
    using namespace plat;
    if (!rh->fr) return;
    if (scriptGoto >= 0) { rh->nextFrame = scriptGoto; scriptGoto = -1; }
    auto pressed = [&](bool PadState::*b) { return pad_.*b && !(prevPad.*b); };
    if (pendTap > 0 && --pendTap == 0) tapAt(-16, pendX, pendY);
    if (pendUp > 0 && --pendUp == 0) holdAt(-12, 0, 0, false);
    static int frame = -1; static std::vector<short> ois; static bool key13 = false, key32 = false;
    static float selX = -1, selY = -1; static bool haveSel = false; static int tapLeft = 0; static float tapX = 0, tapY = 0;
    static bool menuPad = true;                   // menus start with the first entry selected, until the screen is touched
    if (frame != rh->frameIndex) {
        frame = rh->frameIndex; ois = navOis(rh); haveSel = false; tapLeft = 0; holdAt(-30, 0, 0, false); holdAt(-21, 0, 0, false);
        key13 = key32 = false;
        for (auto& g : rh->fr->groups) for (auto& c : g.c) if ((c.code == (int)0xFFFFFFFA - 0) || ((short)(c.code & 0xFFFF) == -6 && (short)(c.code >> 16) == -1)) if (!c.p.empty()) { int k = c.p[0].s1 & 0xFF; if (k == 13) key13 = true; if (k == 32) key32 = true; }
        gNavOn = false;
    }
    gNavBoxOk = false;
    for (auto& t : tch) if (t.id >= 1000 || t.id == 1) { gNavOn = false; menuPad = false; }   // a real finger
    if (tapLeft > 0) { if (--tapLeft == 0) holdAt(-30, tapX, tapY, false); }
    const bool sU = pad_.ly < -0.5f, sD = pad_.ly > 0.5f, sL = pad_.lx < -0.5f, sR = pad_.lx > 0.5f;
    for (int k : {(int)'W', (int)'A', (int)'S', (int)'D', 37, 38, 39, 40, 13, 32, 88, 90}) vk[k] = false;
    vk[27] = pad_.start || pad_.circle;
    // ---- on-screen joystick (vents, 8-bit minigames): D-pad / left stick push it, X / O hold the fire buttons
    Obj* dpad = findObj(rh, "vjoy_dpad.Active", true);
    bool analog = false;
    if (!dpad) { dpad = findObj(rh, "vjoy_stickBack.Active", true); analog = dpad != nullptr; }
    if (dpad) {
        float dx = (pad_.right ? 1.f : 0.f) - (pad_.left ? 1.f : 0.f), dy = (pad_.down ? 1.f : 0.f) - (pad_.up ? 1.f : 0.f);
        if (analog) {   // analog stick: the left stick drives it directly
            float lx = pad_.lx, ly = pad_.ly;
            if (lx * lx + ly * ly > 0.04f) { dx = lx; dy = ly; }
            float l = sqrtf(dx * dx + dy * dy); if (l > 1.f) { dx /= l; dy /= l; }
        }
        float cx, cy; objScreenCenter(rh, dpad, cx, cy);
        float r = std::max(40.f, rh->objWidth(dpad) * (analog ? 0.45f : 0.35f));
        static bool joyOn = false; static int joyFrame = -1;
        bool skip = false;
        if (joyFrame != rh->frameIndex) { if (joyOn) skip = true; holdAt(-13, 0, 0, false); joyOn = false; joyFrame = rh->frameIndex; }
        bool want = (dx != 0 || dy != 0) && !skip;   // after a frame change, lift first and touch the knob again next frame
        if (want && !joyOn) { holdAt(-13, cx, cy, true); joyOn = true; }   // put the finger on the knob first, then push it
        else { holdAt(-13, cx + dx * r, cy + dy * r, want); joyOn = want; }
        Obj* f1 = findObj(rh, "vjoy_fire1.Active", true); Obj* f2 = findObj(rh, "vjoy_fire2.Active", true);
        float fx, fy;
        if (f1 && objScreenCenter(rh, f1, fx, fy)) holdAt(-14, fx, fy, pad_.cross); else holdAt(-14, 0, 0, false);
        if (!f1 && pressed(&PadState::cross)) { vk[13] = key13; vk[32] = key32; }
        if (f2 && objScreenCenter(rh, f2, fx, fy)) holdAt(-15, fx, fy, pad_.circle); else holdAt(-15, 0, 0, false);
        return;
    }
    holdAt(-13, 0, 0, false); holdAt(-14, 0, 0, false); holdAt(-15, 0, 0, false);
    static int kindFrame = -1; static bool office = false, blueprint = false, salvage = false;
    if (kindFrame != rh->frameIndex) {
        kindFrame = rh->frameIndex;
        office = findObj(rh, "office", false) && findObj(rh, "screen status", false);
        blueprint = findObj(rh, "scroll", false) && findObj(rh, "to catalog", false);
        salvage = findObj(rh, "form.Active", false) && findObj(rh, "quietView.Active", false);
        holdAt(-22, 0, 0, false);
    }
    const bool menu = !office && !blueprint;
    std::vector<NavItem> items = navItems(rh, ois);
    // ---- salvage room: down picks up the checklist (D-pad + X tick the boxes, O puts it away), X fires the taser, triangle pauses.
    // The two choices before the salvage starts are picked like any other menu.
    if (salvage) {
        if (pressed(&PadState::triangle)) tapObj(rh, findObj(rh, "HUDPlayPause.Active", true));
        if (!findObj(rh, "throw it back", true)) {
            Obj* vs = findObj(rh, "view stage", false); const int stage = vs ? vs->cval.getInt() : 0;   // 0 room, 2 checklist, 1/3 moving
            static int paperTouch = 0; static bool wasDown = false;
            if (paperTouch > 0 && --paperTouch == 0) holdAt(-22, 0, 0, false);
            const bool dn = pad_.down || sD;
            const bool flip = (stage == 0 && dn && !wasDown) || (stage == 2 && pressed(&PadState::circle));
            wasDown = dn;
            if (flip && !paperTouch) { holdAt(-22, rh->app->w * 0.5f, rh->app->h - 40.f, true); paperTouch = 4; }
            if (stage != 2) {
                if (pressed(&PadState::cross) && !cursorMode) { Obj* skip = findObj(rh, "skip", true); tapObj(rh, skip ? skip : findObj(rh, "HUDShock.Active", true)); }
                if (!cursorMode) { gNavOn = false; return; }
            } else {   // the 15 boxes on the paper (an empty box is an invisible object)
                items.clear();
                for (Obj* o : rh->objects) if (!o->dead && o->def->name == "checkmark.Active") {
                    NavItem it; it.o = o; objScreenBox(rh, o, it.x1, it.y1, it.x2, it.y2); it.cx = (it.x1 + it.x2) / 2; it.cy = (it.y1 + it.y2) / 2; items.push_back(it);
                }
            }
        } else holdAt(-22, 0, 0, false);
        items.erase(std::remove_if(items.begin(), items.end(), [](NavItem& it) { return it.o->def->name == "HUDPlayPause.Active"; }), items.end());
    }
    // ---- open windows in blueprint mode: only their own buttons can be selected
    static int modal = 0; int nowModal = 0;
    if (blueprint) {
        auto starts = [](const std::string& n, const char* p) { return n.compare(0, strlen(p), p) == 0; };
        auto kindOf = [&](const std::string& n) { return starts(n, "btnAd") ? 2 : (starts(n, "app icon") || starts(n, "BucketBob") || starts(n, "btnAttraction") || starts(n, "btnAnimatronic")) ? 1 : 0; };
        for (auto& it : items) nowModal = std::max(nowModal, kindOf(it.o->def->name));
        if (nowModal) items.erase(std::remove_if(items.begin(), items.end(), [&](NavItem& it) { return kindOf(it.o->def->name) != nowModal; }), items.end());
        if (nowModal != modal) { modal = nowModal; haveSel = false; if (menuPad && nowModal) gNavOn = true; }
    }
    // ---- office: the left stick turns left / right (a short press on the side bars), square = computer, triangle = fan
    if (office) {
        static int lastDir = 0, held = 0; int d = sL ? -1 : sR ? 1 : 0;
        if (held > 0 && --held == 0) holdAt(-21, 0, 0, false);
        if (d != 0 && d != lastDir) { holdAt(-21, d < 0 ? 60.f : 1860.f, 470.f, true); held = 3; }
        lastDir = d;
        vk[90] = pad_.square; vk[88] = pad_.triangle;
        // these have their own buttons (square, triangle, select), so the D-pad stays on the monitor
        items.erase(std::remove_if(items.begin(), items.end(), [](NavItem& it) { const std::string& n = it.o->def->name; return n == "mute" || n == "Active" || n == "Active 3"; }), items.end());
    }
    // ---- blueprint mode: the left stick moves the view
    static bool stuck = false;                    // the D-pad found nothing further that way: it moves the view instead
    auto moveView = [&](float dx, float dy) {
        Obj* v = findObj(rh, "olivier_dragNScroll.Active", false); if (!v) return;
        int hw = rh->app->w / 2, hh = rh->app->h / 2;
        v->x = std::max(hw, std::min(rh->fr->w - hw, v->x + (int)lroundf(dx))); v->y = std::max(hh, std::min(rh->fr->h - hh, v->y + (int)lroundf(dy)));
    };
    if (blueprint) {
        float k = rh->timerDelta / 16.f * 26.f, l = sqrtf(pad_.lx * pad_.lx + pad_.ly * pad_.ly);
        if (l > 0.2f) moveView(pad_.lx * l * k, pad_.ly * l * k);
    }
    // ---- selection
    bool nU = pad_.up || (menu && sU), nD = pad_.down || (menu && sD), nL = pad_.left || (menu && sL), nR = pad_.right || (menu && sR);
    static int rep = 0, lastNav = 0; int nav = nU ? 1 : nD ? 2 : nL ? 3 : nR ? 4 : 0; bool go = false;
    if (nav == 0) rep = 0; else if (nav != lastNav) { go = true; rep = 22; } else if (--rep <= 0) { go = true; rep = 8; }
    lastNav = nav;
    int cur = -1;
    if (haveSel) {   // the selected object may have moved or been replaced: keep the nearest one
        float best = 1e18f;
        for (size_t i = 0; i < items.size(); i++) { float dx = items[i].cx - selX, dy = items[i].cy - selY, q = dx * dx + dy * dy; if (q < best) { best = q; cur = (int)i; } }
        // a page is changing: its buttons fade in a moment later, so do not jump to something far away at once
        static int lost = 0;
        if (cur >= 0 && best > 200.f * 200.f && !blueprint) { if (++lost < 45) cur = -1; else lost = 0; } else lost = 0;
    }
    auto first = [&]() { int b = -1;
        if (blueprint) {   // start on the nearest spot where something can be placed, not on the menu buttons
            float bq = 1e18f, mx = rh->app->w * 0.5f, my = rh->app->h * 0.5f;
            for (size_t i = 0; i < items.size(); i++) if (items[i].o->def->name.find("HitBox") != std::string::npos) { float dx = items[i].cx - mx, dy = items[i].cy - my, q = dx * dx + dy * dy; if (q < bq) { bq = q; b = (int)i; } }
            if (b >= 0) return b;
        } for (size_t i = 0; i < items.size(); i++) if (b < 0 || items[i].cy < items[b].cy - 20 || (fabsf(items[i].cy - items[b].cy) <= 20 && items[i].cx < items[b].cx)) b = (int)i; return b; };
    const bool listMenu = menu && [&] { for (auto& it : items) if (it.o->def->name.find("Touchzone") != std::string::npos) return true; return false; }();
    if (listMenu && menuPad && !gNavOn && !items.empty()) { gNavOn = true; cur = first(); }
    if (gNavOn && nowModal && cur < 0 && !items.empty()) cur = first();
    if (go && !items.empty()) {
        menuPad = true; cursorMode = false;
        if (!gNavOn || cur < 0) { gNavOn = true; if (cur < 0) cur = first(); }
        else {
            const NavItem& c = items[cur]; int best = -1, far = -1; float bs = 1e18f, fs = -1;
            for (size_t i = 0; i < items.size(); i++) if ((int)i != cur) {
                float dx = items[i].cx - c.cx, dy = items[i].cy - c.cy;
                float along = nav == 1 ? -dy : nav == 2 ? dy : nav == 3 ? -dx : dx, off = nav <= 2 ? fabsf(dx) : fabsf(dy);
                // distance sideways counts only where the two do not overlap
                float ov = nav <= 2 ? std::min(c.x2, items[i].x2) - std::max(c.x1, items[i].x1) : std::min(c.y2, items[i].y2) - std::max(c.y1, items[i].y1);
                if (ov > 0) off *= 0.3f;
                if (along > 12 && along + off * 2.5f < bs && off < along * 4 + 60) { bs = along + off * 2.5f; best = (int)i; }
                if (along < -12 && ov > 0 && -along > fs) { fs = -along; far = (int)i; }
            }
            if (best >= 0) cur = best; else if (listMenu && far >= 0) cur = far; else stuck = true;
        }
    }
    if (blueprint && nowModal == 1 && gNavOn) {   // buttons of a placed item can hang over the edge: bring them into view
        float dx = 0, dy = 0; for (auto& it : items) { if (it.x1 < 8) dx = -12; if (it.x2 > rh->app->w - 8) dx = 12; if (it.y1 < 8) dy = -12; if (it.y2 > rh->app->h - 8) dy = 12; }
        if (dx != 0 || dy != 0) moveView(dx, dy);
    }
    if (blueprint && nav && stuck && !nowModal) { float k = rh->timerDelta / 16.f * 16.f; moveView(nL ? -k : nR ? k : 0, nU ? -k : nD ? k : 0); }
    if (!nav) stuck = false;
    if (cur >= 0) { haveSel = true; selX = items[cur].cx; selY = items[cur].cy; const NavItem& c = items[cur]; gNavBox[0] = c.x1; gNavBox[1] = c.y1; gNavBox[2] = c.x2; gNavBox[3] = c.y2; gNavBoxOk = true; }
#ifndef __vita__
    if (getenv("FNAF_NAVLOG") && (go || pressed(&PadState::cross) || pressed(&PadState::circle))) { LOG("nav %d on=%d cur=%d of %d:", nav, gNavOn, cur, (int)items.size()); for (auto& i : items) LOG(" [%s %d,%d]", i.o->def->name.c_str(), (int)i.cx, (int)i.cy); LOG("\n"); }
#endif
    auto press = [&](float x, float y) { if (tapLeft > 0) holdAt(-30, tapX, tapY, false); tapX = x; tapY = y; tapLeft = 4; holdAt(-30, x, y, true); };
    if (pressed(&PadState::cross) && !cursorMode) {
        if (items.empty()) {   // nothing to choose: "press to continue" screens and the timing games
            if (key13) vk[13] = true;
            if (key32) vk[32] = true;
            if (!key13 && !key32) press(rh->app->w * 0.5f, rh->app->h * 0.5f);
        } else if (gNavOn && cur >= 0) press(items[cur].cx, items[cur].cy);
        else if (items.size() == 1) press(items[0].cx, items[0].cy);
        else { gNavOn = true; menuPad = true; if (cur < 0) { cur = first(); selX = items[cur].cx; selY = items[cur].cy; haveSel = true; } }
    } else if (pressed(&PadState::cross)) { touchDown(-7, curX, curY); tapLeft = 0; }
    if (cursorMode && !pad_.cross && prevPad.cross) touchUp(-7);
    if (pressed(&PadState::select)) tapObj(rh, findObj(rh, "mute", true));
    if (pressed(&PadState::circle) && nowModal == 1) press(rh->app->w * 0.62f, rh->app->h * 0.9f);   // a tap on the empty floor closes the window
    else if (pressed(&PadState::circle)) {
        for (const char* n : {"btnNo.Active", "btnBack.Active", "btnAdDecline.Active", "review later", "to catalog"}) {
            Obj* o = findObj(rh, n, true); float x, y;
            if (o && layerShown(rh, o) && objScreenCenter(rh, o, x, y)) { press(x, y); break; }
        }
    }
}

// ------------------------------------------------------------ drawing
namespace gfx { void beginCapture(int bg); void panorama(float fB); void warp(int effect, int dir, float a, float b); }
struct PerspInfo { int effect, dir; float a, b; };
bool perspInfo(Run* rh, Obj* o, PerspInfo& pi);   // ext.cpp
void Run::draw() {
    gfx::begin(fr ? fr->bg : 0);
    if (!fr) return;
    bool anyPersp = false;
    PerspInfo pi;
    if (!getenv("FNAF_NOPERSP"))
        for (Obj* o : objects) if (o->def->extKind == EK_PERSP && !o->dead && o->visible && o->shown && o->layer < (int)layerVisible.size() && layerVisible[o->layer] && perspInfo(this, o, pi)) { anyPersp = true; break; }
    if (anyPersp) gfx::beginCapture(fr->bg);
    std::vector<Obj*> sorted(objects.begin(), objects.end());
    std::stable_sort(sorted.begin(), sorted.end(), [](Obj* a, Obj* b) { return a->z < b->z; });
    for (size_t L = 0; L < fr->layers.size(); L++) {
        if (L < layerVisible.size() && !layerVisible[L]) continue;
        LayerDef& ld = fr->layers[L];
        float ox = (ld.options & 1) ? winX * ld.xCoef : (float)winX;
        float oy = (ld.options & 2) ? winY * ld.yCoef : (float)winY;
        for (auto& b : backdrops) {
            if (b.layer != (int)L) continue;
            const ImgInfo* bi = b.img >= 0 ? gfx::info(b.img) : nullptr;
            if (bi && b.type == 0 && (b.w > bi->w || b.h > bi->h)) {   // quick backdrop with a motif: tile it, clipped to its size
                for (int ty = 0; ty < b.h; ty += bi->h) for (int tx = 0; tx < b.w; tx += bi->w) {
                    float px = b.x - ox + tx, py = b.y - oy + ty;
                    if (px > app->w || py > app->h || px + bi->w < 0 || py + bi->h < 0) continue;
                    gfx::imagePart(b.img, px, py, std::min(bi->w, b.w - tx), std::min(bi->h, b.h - ty));
                }
            } else if (bi) gfx::image(b.img, b.x - ox + bi->hx, b.y - oy + bi->hy, 1, 1, 0, 255, 0xFFFFFF, false);
            else gfx::rect(b.x - (int)ox, b.y - (int)oy, b.w, b.h, b.color, 255);
        }
        for (Obj* o : sorted) {
            if (o->layer != (int)L || o->dead || !o->visible || !o->shown) continue;
            if (o->def->extKind == EK_PERSP) {
                if (anyPersp && perspInfo(this, o, pi)) gfx::warp(pi.effect, pi.dir, pi.a, pi.b);
                continue;
            }
            int op = 255 - o->blend;
            if (op <= 0) continue;
            bool indep = (o->def->oeFlags & 2048) != 0;
            float x = o->x - (indep ? (float)winX : ox), y = o->y - (indep ? (float)winY : oy);
            bool add = (o->ink & 0xFF) == 9;
            uint32_t rgb = 0xFFFFFF;
            if (o->ink & 0x1000) { uint32_t p = (uint32_t)o->inkParam; rgb = ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF); }
            switch (o->type) {
                case 2:
                    if (o->img >= 0) gfx::image(o->img, x, y, o->scaleX, o->scaleY, o->angle, op, rgb, add);
                    break;
                case 3:
                    gfx::text(o->textFont, o->text, (int)x, (int)y, o->boxW, o->boxH, o->textColor, o->textFlags & 0xF, op);
                    if (o->def->name == "textCopyright.String")
                        gfx::text(o->textFont, "Ported to PS Vita by Nox", (int)x, (int)y - o->boxH, o->boxW, o->boxH, o->textColor, o->textFlags & 0xF, op);
                    break;
                case 7: {
                    OIDef* d = o->def;
                    std::string s;
                    if (o->cval.t == Value::DBL) s = fmt_double(o->cval.d); else s = std::to_string(o->cval.getInt());
                    if (d->dtype == 1 && !d->cframes.empty()) {
                        int tw = 0, th = 0;
                        std::vector<int> imgs;
                        for (char ch : s) {
                            int idx = -1;
                            if (ch >= '0' && ch <= '9') idx = ch - '0'; else if (ch == '-') idx = 10; else if (ch == '+') idx = 11; else if (ch == '.') idx = 12; else if (ch == 'e') idx = 13;
                            if (idx >= 0 && idx < (int)d->cframes.size() && d->cframes[idx] >= 0) { imgs.push_back(d->cframes[idx]); auto* ii = gfx::info(d->cframes[idx]); if (ii) { tw += ii->w; th = std::max(th, ii->h); } }
                        }
                        float cx = x - tw;
                        for (int h : imgs) { auto* ii = gfx::info(h); if (!ii) continue; gfx::image(h, cx + ii->hx, y - th + ii->hy, 1, 1, 0, op, 0xFFFFFF, false); cx += ii->w; }
                    } else if (d->dtype == 4 && !d->cframes.empty()) {
                        int n = (int)d->cframes.size();
                        double v = o->cval.getDouble(), mn = o->cmin, mx = o->cmax;
                        int idx = mx > mn ? (int)((v - mn) * (n - 1) / (mx - mn) + 0.5) : 0;
                        idx = std::max(0, std::min(n - 1, idx));
                        if (d->cframes[idx] >= 0) gfx::image(d->cframes[idx], x, y, 1, 1, 0, op, 0xFFFFFF, false);
                    } else if (d->dtype == 2 || d->dtype == 3) {
                        double v = o->cval.getDouble(), mn = o->cmin, mx = o->cmax;
                        double f = mx > mn ? std::max(0.0, std::min(1.0, (v - mn) / (mx - mn))) : 0;
                        int w = o->boxW, h = o->boxH;
                        if (f * (d->dtype == 3 ? w : h) < 1) break;   // empty bar
                        if (d->dtype == 3) gfx::rect((int)x, (int)y, (int)(w * f), h, o->textColor, op);   // bars hang from their top left corner
                        else { int hh = (int)(h * f); gfx::rect((int)x, (int)y + h - hh, w, hh, o->textColor, op); }
                    } else if (d->dtype == 5) {
                        gfx::text(d->font, s, (int)x - o->boxW, (int)y - o->boxH, o->boxW, o->boxH, o->textColor, 2, op);
                    }
                    break;
                }
                default:
                    if (o->def->extKind == EK_KYSO) { if (o->img >= 0) gfx::image(o->img, x, y, o->scaleX, o->scaleY, o->angle, op, rgb, add); break; }
                    if (o->ext && o->ext->draws()) o->ext->draw(this);
                    break;
            }
        }
    }
    drawNav();
    if (plat::cursorVisible()) {
        gfx::rect(plat::cursorX() - 6, plat::cursorY() - 1, 13, 3, 0xFFFFFF, 220);
        gfx::rect(plat::cursorX() - 1, plat::cursorY() - 6, 3, 13, 0xFFFFFF, 220);
    }
}

// ------------------------------------------------------------ main
void touchReset();

int main(int argc, char** argv) {
#ifdef __vita__
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
    sceIoMkdir("ux0:data/fnafps", 0777);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    {   // game data: ux0:data/fnafps/game/ (copied by the user), else inside the VPK
        FILE* t = fopen("ux0:data/fnafps/game/game.ccn", "rb");
        if (t) { fclose(t); DATA_DIR_S = "ux0:data/fnafps/game/"; }
    }
#else
    if (getenv("FNAF_DATA")) DATA_DIR_S = getenv("FNAF_DATA");
    if (getenv("FNAF_SAVE")) SAVE_DIR_S = getenv("FNAF_SAVE");
    if (getenv("FNAF_FONTS")) FONT_DIR_S = getenv("FNAF_FONTS");
#endif
    if (getenv("FNAF_HEADLESS")) { SDL_setenv("SDL_VIDEODRIVER", "dummy", 1); SDL_setenv("SDL_AUDIODRIVER", "dummy", 1); }
#ifdef __vita__
    // audio, buttons and touch go straight to the system on the Vita; SDL only does video
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) < 0) { LOG("SDL init: %s\n", SDL_GetError()); return 1; }
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
#else
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) < 0) { LOG("SDL init: %s\n", SDL_GetError()); return 1; }
#endif
#ifndef __vita__
    for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_IsGameController(i)) { plat::pad = SDL_GameControllerOpen(i); break; }
#endif
    App* app = new App();
    if (!app->load(data_path("game.ccn"))) {
        LOG("load failed\n");
        gfx::init(1024, 768, 960, 544);
        for (int i = 0; i < 60 * 60 && !plat::quitRequested(); i++) {
            plat::pollInput();
            if (plat::pad_.start) break;
            gfx::begin(0);
            gfx::rect(0, 0, 1024, 768, 0, 255);
            namespace G = gfx;
            G::text(-1, "Game data not found.", 0, 300, 1024, 60, 0xFFFFFF, 1, 255);
            G::text(-1, "Copy the game folder to ux0:data/fnafps/game/", 0, 370, 1024, 60, 0xCCCCCC, 1, 255);
            G::text(-1, "(see README). Press START to exit.", 0, 420, 1024, 60, 0x999999, 1, 255);
            G::end();
        }
        SDL_Quit();
#ifdef __vita__
        sceKernelExitProcess(0);
#endif
        return 1;
    }
    gApp = app;
    if (!gfx::init(app->w, app->h, 960, 544)) return 1;
    plat::AW = app->w; plat::AH = app->h;
    gfx::setFonts(&app->fonts);
    bool headless = getenv("FNAF_HEADLESS") != nullptr;
    if (!headless || getenv("FNAF_AUDIO")) snd::init(); else snd::initSilent();
    const char* scr = getenv("FNAF_SCRIPT");
    if (scr) plat::loadScript(scr);
    int startFrame = getenv("FNAF_FRAME") ? atoi(getenv("FNAF_FRAME")) : 0;
    Run* rh = new Run();
    rh->init(app);
    rh->startFrame(startFrame);
    uint64_t last = SDL_GetTicks64();
    int64_t simTime = 0;
    int frameMs = 1000 / std::max(1, app->frameRate);
    int maxMs = getenv("FNAF_RUNMS") ? atoi(getenv("FNAF_RUNMS")) : -1;
    while (!rh->quit) {
        plat::pollInput();
        if (plat::quitRequested()) break;
        int64_t dt;
        if (headless) dt = frameMs;
        else { uint64_t now = SDL_GetTicks64(); dt = (int64_t)(now - last); last = now; if (dt > 100) dt = 100; if (dt < 1) dt = 1; }
        simTime += dt;
        bool shot = false; std::string shotName;
        if (scr) { plat::prevPad = plat::pad_; plat::scriptStep(simTime, shot, shotName); }
        controlButtons(rh);
        rh->timerDelta = dt; rh->timer += dt;
        if (headless && !getenv("FNAF_AUDIO")) snd::advance((int)dt);
        uint64_t tp0 = SDL_GetPerformanceCounter();
        rh->step();
        uint64_t tp1 = SDL_GetPerformanceCounter();
        if (getenv("FNAF_PROF")) { static double acc = 0; static int n = 0; acc += (tp1 - tp0) * 1e6 / SDL_GetPerformanceFrequency(); if (++n == 30) { LOG("step avg %.0f us at t=%d winX=%d winY=%d\n", acc / n, (int)simTime, rh->winX, rh->winY); acc = 0; n = 0; } }
        panelCursorAfterStep(rh);
        if (rh->nextFrame >= 0 && !rh->quit) {
            int nf = rh->nextFrame;
            rh->endFrame();
            touchReset();
            if (nf >= (int)app->frameOffsets.size()) { LOG("next frame %d out of range: exit\n", nf); break; }
            rh->startFrame(nf);
        }
        gfx::pump(12u << 20);
        rh->draw();
        if (shot && shotName == "DUMP") {
            for (Obj* o : rh->objects) { int a, b, c, d; rh->bbox(o, a, b, c, d); LOG("obj%s %s oi=%d t=%d pos=%d,%d box=%d,%d-%d,%d L%d vis=%d shown=%d img=%d anim=%d fr=%d blend=%d z=%d v0=%g v1=%g c=%g fl=%x\n", (o->mv && o->mv->type == 5) ? "[path]" : "", o->def->name.c_str(), o->oi, o->type, o->x, o->y, a, b, c, d, o->layer, o->visible, o->shown, o->img, o->raAnimOn, o->raAnimFrame, o->blend, o->z, o->values.size() > 0 ? o->values[0].getDouble() : 0.0, o->values.size() > 1 ? o->values[1].getDouble() : 0.0, o->cval.getDouble(), o->flags); }
            for (size_t i = 0; i < rh->gvals.size(); i++) if (rh->gvals[i].getDouble() != 0) LOG("g%d=%g ", (int)i, rh->gvals[i].getDouble());
            for (auto& kv : rh->grp) LOG("grp%d=%d ", kv.first, kv.second.active);
            LOG("\n");
            for (Obj* o : rh->objects) if (o->type == 7 && o->def->name == "play counter") LOG("pc dtype=%d n=%d min=%d max=%d box=%d,%d\n", o->def->dtype, (int)o->def->cframes.size(), o->cmin, o->cmax, o->boxW, o->boxH);
        } else if (shot) gfx::screenshot(shotName.c_str());
        gfx::end();
        if (maxMs >= 0 && simTime >= maxMs) break;
    }
    snd::shutdown();
    gfx::shutdown();
    SDL_Quit();
#ifdef __vita__
    sceKernelExitProcess(0);
#endif
    return 0;
}
