// SPDX-License-Identifier: GPL-3.0-or-later
/* Host test of the decoder's part of the picture (src/decoder_msdk.cpp set_area) on a small stand-in for the
 * unit's Media SDK, which makes real pixels: VPP reads the rect the surface has (an error when it is not the
 * one VPP was set up for) and scales it into its output's rect, and the decoder writes its own rect over the
 * surface's until its task is waited for, as waze-on-cluster found reason to expect.
 *
 * The pictures: 1920x720 is Maps on cluster 0.18.0+'s, the map (luma 200) in its 1088x480 at 0,0 and black
 * around it; any other size is luma 100 whole. */
#include "decoder_msdk.h"
#include "mfx/mfxplugin.h"
#include "mfx/mfxvideo.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)

namespace {
int session_token, decode_task, vpp_task;
int inits, resets, vpp_inits;
bool reset_fails, vpp_init_fails;
mfxFrameInfo seq, vin, vout_info;
mfxFrameSurface1 *decoding_into;

int luma(int x, int y) { return seq.CropW == 1920 && seq.CropH == 720 ? (x < 1088 && y < 480 ? 200 : 16) : 100; }

// the SPS: 67, width / 16, height / 8
bool size_of(const mfxBitstream *bs, mfxFrameInfo *i)
{
    const mfxU8 *p = bs->Data + bs->DataOffset;
    for (mfxU32 k = 0; k + 6 < bs->DataLength; k++)
        if (!p[k] && !p[k + 1] && p[k + 2] == 1 && (p[k + 3] & 31) == 7) {
            std::memset(i, 0, sizeof *i);
            i->CropW = p[k + 4] * 16, i->CropH = p[k + 5] * 8;
            i->Width = i->CropW, i->Height = (i->CropH + 15) & ~15;
            return true;
        }
    return false;
}
}

extern "C" {
void *vaGetDisplayDRM(int) { return &session_token; }
int vaInitialize(void *, int *, int *) { return 0; }
int vaTerminate(void *) { return 0; }
const char *vaErrorStr(int) { return "fake"; }

mfxStatus MFXInit(mfxIMPL, mfxVersion *, mfxSession *s) { *s = (mfxSession)&session_token; return MFX_ERR_NONE; }
mfxStatus MFXInitEx(mfxInitParam, mfxSession *s) { *s = (mfxSession)&session_token; return MFX_ERR_NONE; }
mfxStatus MFXClose(mfxSession) { return MFX_ERR_NONE; }
mfxStatus MFXVideoCORE_SetHandle(mfxSession, mfxHandleType, mfxHDL) { return MFX_ERR_NONE; }
mfxStatus MFXVideoUSER_Register(mfxSession, mfxU32, const mfxPlugin *) { return MFX_ERR_UNSUPPORTED; }
mfxStatus MFXVideoUSER_Unregister(mfxSession, mfxU32) { return MFX_ERR_NONE; }

mfxStatus MFXVideoDECODE_DecodeHeader(mfxSession, mfxBitstream *bs, mfxVideoParam *par)
{
    return size_of(bs, &par->mfx.FrameInfo) ? MFX_ERR_NONE : MFX_ERR_MORE_DATA;
}
mfxStatus MFXVideoDECODE_QueryIOSurf(mfxSession, mfxVideoParam *, mfxFrameAllocRequest *r) { r->NumFrameSuggested = 3; return MFX_ERR_NONE; }
mfxStatus MFXVideoDECODE_Init(mfxSession, mfxVideoParam *par) { seq = par->mfx.FrameInfo; ++inits; return MFX_ERR_NONE; }
mfxStatus MFXVideoDECODE_Close(mfxSession) { return MFX_ERR_NONE; }
mfxStatus MFXVideoDECODE_DecodeFrameAsync(mfxSession, mfxBitstream *bs, mfxFrameSurface1 *work, mfxFrameSurface1 **out, mfxSyncPoint *sync)
{
    if (!bs || !bs->DataLength) return MFX_ERR_MORE_DATA;
    mfxFrameInfo i;
    if (size_of(bs, &i)) {
        if (i.CropW > seq.Width || i.CropH > seq.Height) return MFX_ERR_INCOMPATIBLE_VIDEO_PARAM;
        seq.CropW = i.CropW, seq.CropH = i.CropH;   // a smaller one: compatible, decoded on
    }
    bs->DataOffset += bs->DataLength, bs->DataLength = 0;
    decoding_into = *out = work;
    *sync = (mfxSyncPoint)&decode_task;
    return MFX_ERR_NONE;
}
mfxStatus MFXVideoVPP_QueryIOSurf(mfxSession, mfxVideoParam *, mfxFrameAllocRequest r[2]) { r[0].NumFrameSuggested = 1; return MFX_ERR_NONE; }
static mfxStatus vpp_set(mfxVideoParam *par) { vin = par->vpp.In, vout_info = par->vpp.Out; return MFX_ERR_NONE; }
mfxStatus MFXVideoVPP_Init(mfxSession, mfxVideoParam *par) { ++vpp_inits; return vpp_init_fails ? MFX_ERR_UNSUPPORTED : vpp_set(par); }
mfxStatus MFXVideoVPP_Reset(mfxSession, mfxVideoParam *par) { ++resets; return reset_fails ? MFX_ERR_INCOMPATIBLE_VIDEO_PARAM : vpp_set(par); }
mfxStatus MFXVideoVPP_Close(mfxSession) { return MFX_ERR_NONE; }
static void own_rect()
{
    if (!decoding_into) return;
    decoding_into->Info.CropX = decoding_into->Info.CropY = 0;
    decoding_into->Info.CropW = seq.CropW, decoding_into->Info.CropH = seq.CropH;
    decoding_into = nullptr;
}
mfxStatus MFXVideoVPP_RunFrameVPPAsync(mfxSession, mfxFrameSurface1 *in, mfxFrameSurface1 *out, mfxExtVppAuxData *, mfxSyncPoint *sync)
{
    own_rect();   // a decode nobody waited for ends now, over whatever was set
    const mfxFrameInfo &r = in->Info, &o = vout_info;
    if (r.CropX != vin.CropX || r.CropY != vin.CropY || r.CropW != vin.CropW || r.CropH != vin.CropH) return MFX_ERR_INVALID_VIDEO_PARAM;
    if (out->Info.CropW != o.CropW || out->Info.CropX != o.CropX) return MFX_ERR_INVALID_VIDEO_PARAM;
    for (int y = 0; y < o.CropH; y++)
        for (int x = 0; x < o.CropW; x++)
            out->Data.Y[(o.CropY + y) * out->Data.Pitch + o.CropX + x] =
                (mfxU8)luma(r.CropX + x * r.CropW / o.CropW, r.CropY + y * r.CropH / o.CropH);
    *sync = (mfxSyncPoint)&vpp_task;
    return MFX_ERR_NONE;
}
mfxStatus MFXVideoCORE_SyncOperation(mfxSession, mfxSyncPoint s, mfxU32)
{
    if (s == (mfxSyncPoint)&decode_task) own_rect();
    return MFX_ERR_NONE;
}
}

namespace {
struct Box { int x0 = 9999, y0 = 9999, x1 = -1, y1 = -1, n = 0; };
Box shown;      // where the last frame is brighter than black
int frames;

void picture(const woc::VideoFrame &f)
{
    CHECK(f.w == 816 && f.h == 360);
    ++frames;
    shown = Box();
    for (int y = 0; y < 360; y++)
        for (int x = 0; x < 816; x++)
            if (f.y[y * f.pitch + x] > 50) {
                shown.n++;
                if (x < shown.x0) shown.x0 = x;
                if (y < shown.y0) shown.y0 = y;
                if (x > shown.x1) shown.x1 = x;
                if (y > shown.y1) shown.y1 = y;
            }
}
bool whole() { return shown.n == 816 * 360; }

std::vector<uint8_t> key(int w, int h) { return {0, 0, 0, 1, 0x67, (uint8_t)(w / 16), (uint8_t)(h / 8), 9, 0, 0, 0, 1, 0x68, 9, 0, 0, 0, 1, 0x65, 0x88, 9}; }
const std::vector<uint8_t> P = {0, 0, 0, 1, 0x41, 0x9a, 9};

bool feed(woc::Decoder &d, const std::vector<uint8_t> &au, std::string *err)
{
    const int before = frames;
    err->clear();
    const bool ok = d.feed(au.data(), au.size(), picture, err, true);
    if (ok) CHECK(frames == before + 1);
    return ok;
}
woc::SourceArea area(uint32_t w, uint32_t h, uint32_t x, uint32_t y)
{
    woc::SourceArea a;
    a.seq_w = 1920, a.seq_h = 720, a.w = w, a.h = h, a.x = x, a.y = y;
    return a;
}
}

int main()
{
    std::string err;
    {   // 0.1.27: the whole 1920x720 picture, the map 57 % of the width in the top left (the car's photo, 2026-12-23)
        woc::Decoder d;
        CHECK(d.init("/dev/null", 816, 360, false, false, &err, false));
        CHECK(feed(d, key(1920, 720), &err));
        std::printf("  taken whole: the map at %d,%d %dx%d of 816x360\n", shown.x0, shown.y0, shown.x1 - shown.x0 + 1, shown.y1 - shown.y0 + 1);
        CHECK(shown.x0 == 0 && shown.x1 + 1 >= 461 && shown.x1 + 1 <= 463);
    }
    woc::Decoder d;
    CHECK(d.init("/dev/null", 816, 360, false, false, &err, false));
    CHECK(d.source_w() == 0);
    d.set_area(area(1088, 480, 0, 0));
    CHECK(feed(d, key(1920, 720), &err) && whole());
    CHECK(d.source_w() == 1920 && d.source_h() == 720);
    CHECK(feed(d, P, &err) && whole());
    std::printf("  its area alone: the map fills the output\n");

    // another area while it runs: VPP reset in place, the decoder (its references) kept
    const int i0 = inits, r0 = resets;
    d.set_area(area(1920, 720, 0, 0));
    CHECK(feed(d, P, &err) && !whole() && shown.x1 + 1 <= 463);
    d.set_area(area(544, 240, 544, 240));
    CHECK(feed(d, P, &err) && whole());
    d.set_area(area(544, 240, 544, 240));
    CHECK(feed(d, P, &err));
    CHECK(inits == i0 && resets == r0 + 2);
    // one of another shape: whole inside the output, black bars where the one before had its picture
    d.set_area(area(240, 480, 0, 0));
    CHECK(feed(d, P, &err) && shown.y0 == 0 && shown.y1 == 359 && shown.x1 - shown.x0 + 1 == 180);
    std::printf("  another area while it runs: VPP reset, no new sequence\n");

    // a reset VPP refuses: closed and set up again; refused too: the sequence given up until an SPS
    reset_fails = true;
    const int v0 = vpp_inits;
    d.set_area(area(1088, 480, 0, 0));
    CHECK(feed(d, P, &err) && whole() && vpp_inits == v0 + 1 && inits == i0);
    vpp_init_fails = true;
    d.set_area(area(544, 240, 0, 0));
    CHECK(!feed(d, P, &err) && !d.decoding() && err.find("waiting for an SPS") != std::string::npos);
    reset_fails = vpp_init_fails = false;
    CHECK(feed(d, key(1920, 720), &err) && whole() && d.decoding());
    std::printf("  VPP refusing: set up again, or the next SPS waited for\n");

    // the stream back at the map's own size (Maps on cluster removed or older), which the library takes as
    // compatible: a new sequence, the whole picture; and to 1920x720 again
    d.set_area(area(1088, 480, 0, 0));
    CHECK(feed(d, key(1920, 720), &err) && whole());
    const int i1 = inits;
    CHECK(feed(d, key(1088, 480), &err) && whole() && inits == i1 + 1 && d.source_w() == 1088);
    CHECK(feed(d, P, &err) && whole());
    CHECK(feed(d, key(1920, 720), &err) && whole() && d.source_w() == 1920);
    CHECK(feed(d, key(1920, 720), &err) && inits == i1 + 2);   // the same size: the sequence goes on
    std::printf("  the stream's size changing: a new sequence each time, the area only at its own size\n");
    std::printf("decoder_area_test: all passed\n");
    return 0;
}
