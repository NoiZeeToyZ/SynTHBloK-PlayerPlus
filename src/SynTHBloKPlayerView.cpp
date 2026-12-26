#include "plugin.hpp"
#include "BoldFont.hpp"
#include "PlayerLink.hpp"
#include "OledUi.hpp"
#include "NztSoftKey.hpp"
#include "SynTHBloKPlayerView_layout.hpp"
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <vector>

namespace {

struct NoteRect { float t0, t1; uint8_t note; };

struct LaneData {
    std::vector<NoteRect> notes;
    int minN = 127, maxN = 0;
    bool has = false;
};

std::string noteName(int n) {
    static const char* nm[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    n = std::min(127, std::max(0, n));
    char b[8];
    snprintf(b, sizeof b, "%s%d", nm[n % 12], n / 12 - 1);
    return b;
}

}

struct SynTHBloKPlayerView : Module {
    enum LightIds { LINK_LIGHT, NUM_LIGHTS };

    SynTHBloKPlayerView() {
        config(0, 0, 0, NUM_LIGHTS);
    }

    PlayerLink* link() {
        Module* lm = leftExpander.module;
        if (!lm) return nullptr;
        auto* prov = dynamic_cast<PlayerLinkProvider*>(lm);
        return prov ? prov->playerLink() : nullptr;
    }

    void process(const ProcessArgs& args) override {
        lights[LINK_LIGHT].setSmoothBrightness(link() ? 1.f : 0.f, args.sampleTime);
    }
};

#undef nvgFillColor
#undef nvgStrokeColor
#include "MixLook.hpp"
namespace {
inline NVGcolor pvGrey(int v, int a = 255) { return nvgRGBA(v, v, v, a); }
inline NVGcolor pvAcc(int a = 255) { return nvgRGBA(0xff, 0x7a, 0x00, a); }
const NVGcolor PV_DISP = nvgRGB(0x08, 0x08, 0x08), PV_OFF = nvgRGB(0x2c, 0x2c, 0x2e), PV_INK = nvgRGBA(20, 10, 2, 255);

struct PVTitle : TransparentWidget {
    const char* name = "";
    const char* desc = "";
    void draw(const DrawArgs& args) override {
        nztHeaderTitle(args.vg, this, name, desc);
    }
    static PVTitle* create(const char* name, const char* desc) {
        PVTitle* t = createWidget<PVTitle>(mm2px(Vec(11.5f, 0.f)));
        t->box.size = mm2px(Vec(130.f, 7.f));
        t->name = name; t->desc = desc;
        return t;
    }
};
}

static inline NVGcolor pvTrk(int l) { return nztRampCol((float) (l & 15) / 15.f); }

struct PlayerViewDisplay : TransparentWidget {
    SynTHBloKPlayerView* module = nullptr;
    std::shared_ptr<window::Font> font;
    float zoomBars = 4.f;
    double zoomT = -10.0;
    uint32_t hidden = 0;
    uint32_t seenVersion = 0xffffffffu;
    LaneData lanes[16];
    std::vector<std::string> names;
    std::vector<double> clk;
    double tickTime(double tick, double spb) const {
        if (clk.size() < 2) return tick * spb / 16.0;
        double mx = (double) (clk.size() - 1);
        if (tick <= 0.0) return clk[0] + tick * (clk[1] - clk[0]);
        if (tick >= mx) return clk.back() + (tick - mx) * (clk.back() - clk[clk.size() - 2]);
        size_t i = (size_t) tick; double f = tick - (double) i;
        return clk[i] + f * (clk[i + 1] - clk[i]);
    }
    double length = 0.0, bpm = 120.0;
    std::string label;
    int nlanes = 0;
    bool demo = false;
    int kind = 0;
    struct LogEv { float t; uint8_t lane, note, vel; };
    std::vector<LogEv> allOn;
    size_t logIdx = 0;
    double lastEl = -1.0;
    struct Line { double t; int lane, note, vel; };
    std::vector<Line> lines;
    float scrollOff = 0.f;
    float lvl[16] = {0};
    int lastNote[16] = {60,60,60,60,60,60,60,60,60,60,60,60,60,60,60,60};
    double lastT = 0.0;

    float sm[16] = {0}, imp[16] = {0};
    uint32_t prevAct = 0;
    void smooth(PlayerLink* lk) {
        double now = system::getTime();
        float dt = lastT > 0.0 ? (float) std::min(0.2, now - lastT) : 0.016f;
        lastT = now;
        uint32_t act = lk ? lk->activeMask.load() : 0;
        for (int l = 0; l < 16; l++) {
            bool on = (act >> l) & 1u;
            float target = on ? 1.f : 0.f;

            float tau = target > sm[l] ? 0.045f : 0.38f;
            sm[l] += (target - sm[l]) * (1.f - std::exp(-dt / tau));
            if (on && lk) {
                int nn = 60 + (int) std::lround(lk->pitchNow[l].load() * 12.f);
                if (!((prevAct >> l) & 1u) || nn != lastNote[l]) imp[l] = 1.f;
                lastNote[l] = nn;
            }
            imp[l] *= std::exp(-dt / 0.22f);
            lvl[l] = std::max(sm[l] * 0.75f, imp[l]);
        }
        prevAct = act;
    }

    void ensureFont() {
        if (!font) font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
    }
    void text(const DrawArgs& a, float x, float y, const std::string& s, float size, NVGcolor c, int align) {
        ensureFont();
        if (!font) return;
        nvgFontFaceId(a.vg, font->handle);
        nvgFontSize(a.vg, size);
        nvgFillColor(a.vg, c.r == c.g && c.g == c.b && c.r > 0.55f ? nvgRGB(0xe6, 0xe6, 0xe6) : c);
        nvgTextAlign(a.vg, align);
        nvgText(a.vg, x, y, s.c_str(), nullptr);
    }

    void refresh(PlayerLink* lk) {
        uint32_t v = lk->version.load();
        if (v == seenVersion) return;
        std::vector<std::shared_ptr<synthblok::MidiSong>> songs;
        std::vector<int> starts;
        {
            std::lock_guard<std::mutex> g(lk->m);
            songs = lk->songs; starts = lk->starts; names = lk->laneNames; clk = lk->clock;
            length = lk->length; bpm = lk->bpm; nlanes = lk->lanes; label = lk->label;
        }
        for (auto& l : lanes) { l.notes.clear(); l.minN = 127; l.maxN = 0; l.has = false; }
        allOn.clear(); lines.clear(); logIdx = 0; lastEl = -1.0;
        for (size_t i = 0; i < songs.size(); i++) {
            const synthblok::MidiSong& s = *songs[i];
            static double open[16][128];
            for (int l = 0; l < 16; l++) for (int n = 0; n < 128; n++) open[l][n] = -1.0;
            for (const auto& e : s.ev) {
                int gl = (int) e.lane + starts[i];
                if (gl < 0 || gl >= 16) continue;
                if (e.on) {
                    allOn.push_back({(float) e.t, (uint8_t) gl, e.note, e.vel});
                    if (open[gl][e.note] < 0.0) open[gl][e.note] = e.t;
                } else if (open[gl][e.note] >= 0.0) {
                    double t0 = open[gl][e.note];
                    open[gl][e.note] = -1.0;
                    lanes[gl].notes.push_back({(float) t0, (float) e.t, e.note});
                }
            }
            for (int l = 0; l < 16; l++)
                for (int n = 0; n < 128; n++)
                    if (open[l][n] >= 0.0 && l - 0 >= 0) {

                        int fl = l - starts[i];
                        if (fl >= 0 && fl < s.lanes) lanes[l].notes.push_back({(float) open[l][n], (float) s.length, (uint8_t) n});
                    }
        }
        for (auto& l : lanes)
            for (auto& n : l.notes) { l.has = true; l.minN = std::min(l.minN, (int) n.note); l.maxN = std::max(l.maxN, (int) n.note); }
        std::stable_sort(allOn.begin(), allOn.end(), [](const LogEv& a, const LogEv& b) { return a.t < b.t; });
        seenVersion = v;
    }

    static constexpr float PAD = 4.f;
    float rollH() const { return box.size.y; }
    static constexpr float LOOP_Y = 31.f, LOOP_H = 10.f, BTN_Y = 44.f, BTN_H = 12.f, PRE_Y = 59.f, PRE_H = 13.f;
    static float loopX0() { return PAD + 30.f; }
    static float loopW(float W) { return W - PAD - 2.f - loopX0(); }
    static constexpr int NBTN = 3, NPRE = 9, MAXLOOP = 128;
    static float btnW(int i) { return i == 2 ? 32.f : 15.f; }
    static float preW(float W) { return (W - 2.f * PAD - 3.f * (NPRE - 1)) / (float) NPRE; }
    static float preX(float W, int i) { return PAD + (preW(W) + 3.f) * (float) i; }
    static int presetBeats(int i) { static const int v[NPRE] = {1, 2, 3, 4, 8, 16, 32, 64, 128}; return v[i]; }
    static float btnX(float W, int i) {
        float x = W - PAD - 2.f;
        for (int k = NBTN - 1; k >= i; k--) { x -= btnW(k); if (k > i) x -= 3.f; }
        return x;
    }

    bool dragLoop = false, dragMoved = false; int anchorBar = 0; float dragX = 0.f;
    int beatAtX(float x, int tb) const {
        float bw = loopW(box.size.x) / (float) std::max(1, tb);
        return std::max(0, std::min(tb - 1, (int) std::floor((x - loopX0()) / bw)));
    }
    int snapUnit(int tb) const { return loopW(box.size.x) / (float) std::max(1, tb) >= 4.f ? 1 : 4; }
    static void setLoop(PlayerLink* lk, int start, int len, int bt) {
        if (len <= 0) { lk->loopStart = 0; lk->loopLen = 0; return; }
        len = std::min(len, MAXLOOP);
        if (start <= 0 && len >= bt) { lk->loopStart = 0; lk->loopLen = 0; return; }
        start = std::max(0, std::min(bt - 1, start)); len = std::max(1, std::min(len, bt - start));
        lk->loopStart = start; lk->loopLen = len;
    }
    int lastLen = 4;
    void applyLoop(PlayerLink* lk, int start, int len, int bt) {
        setLoop(lk, start, len, bt);
        int n = lk->loopLen.load();
        if (n > 0) lastLen = n;
    }
    bool inRoll(Vec p) const { return true; }

    void drawRoll(const DrawArgs& a, PlayerLink* lk, float W, float H) {
        std::vector<int> vis;
        const uint32_t muted = lk ? lk->muteMask.load() : 0u;
        for (int l = 0; l < 16; l++) if (lanes[l].has && !(hidden & (1u << l))) vis.push_back(l);
        if (vis.empty()) {
            text(a, W * 0.5f, H * 0.5f, lk ? "NO MIDI LOADED  -  LOAD A FILE IN THE PLAYER" : "DOCK ME TO THE RIGHT OF THE PLAYER", 11.f,
                 pvGrey(0x9a), NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            return;
        }
        float gx = 16.f, rx = gx + 3.f, rw = W - rx - PAD;
        float top = PAD, avail = H - 2.f * PAD;
        float bh = avail / (float) vis.size();

        double spb = clk.size() > 16 ? (clk.back() - clk.front()) * 16.0 / (double) (clk.size() - 1) : 240.0 / std::max(20.0, bpm);
        double zb = std::max(1.0, std::min(64.0, (double) zoomBars));
        double lsT = 0.0, leT = 0.0;
        const bool loopOn = lk && lk->loopLen.load() > 0;
        if (loopOn) {
            lsT = tickTime(lk->loopStart.load() * 4.0, spb); leT = tickTime((lk->loopStart.load() + lk->loopLen.load()) * 4.0, spb);
            while (zb < 64.0 && leT - lsT > 0.84 * zb * spb) zb = std::min(64.0, zb * 2.0);
        }
        double win = zb * spb;
        double el = lk ? lk->elapsed.load() : 0.0;
        double t0w = el - 0.2 * win;

        if (loopOn && leT - lsT <= 0.84 * win) t0w = lsT - 0.08 * win;
        double t1w = t0w + win;
        double pps = rw / win;
        float phx = rx + (float) ((el - t0w) * pps);

        long b0 = std::max(0L, (long) std::floor(t0w / spb) - 3);
        for (long bi = b0; bi < 4096; bi++) {
            double tb2 = tickTime((double) bi * 16.0, spb);
            if (tb2 > t1w) break;
            float x = rx + (float) ((tb2 - t0w) * pps);
            if (x < rx || x > rx + rw) continue;
            bool major = (bi % 4) == 0;
            nvgBeginPath(a.vg); nvgMoveTo(a.vg, x, top); nvgLineTo(a.vg, x, top + avail);
            nvgStrokeWidth(a.vg, 0.5f);
            nvgStrokeColor(a.vg, pvGrey(0xb4, major ? 55 : 22));
            nvgStroke(a.vg);
        }

        for (size_t k = 0; k < vis.size(); k++) {
            int l = vis[k];
            float y0 = top + bh * (float) k;
            const float lv = 0.f;
            const bool mu = (muted >> l) & 1u;

            nvgBeginPath(a.vg); nvgRoundedRect(a.vg, rx, y0 + 0.5f, rw, bh - 1.f, 2.f);
            nvgFillColor(a.vg, nvgLerpRGBA(nvgRGB(0x1a, 0x1a, 0x1c), PV_OFF, lv));
            nvgFill(a.vg);

            char b[8]; snprintf(b, sizeof b, "%02d", l + 1);
            {   const float nl = lvl[l];
                float cy = y0 + bh * 0.5f, bwid = 14.f, bhei = std::min(12.f, bh - 2.f);
                nvgBeginPath(a.vg); nvgRoundedRect(a.vg, gx - bwid - 1.f, cy - bhei * 0.5f, bwid, bhei, 3.f);

                NVGcolor tcb = pvTrk(l);
                nvgFillColor(a.vg, mu ? pvGrey(0x1e) : nvgLerpRGBA(nvgLerpRGBA(PV_OFF, tcb, 0.35f), nvgLerpRGBA(tcb, nvgRGB(0xff, 0xff, 0xff), 0.1f), std::min(1.f, nl))); nvgFill(a.vg);
                text(a, gx - bwid * 0.5f - 1.f, cy, b, 8.f, mu ? pvGrey(0x6e) : nl > 0.55f ? PV_INK : nvgLerpRGBA(tcb, nvgRGB(0xff, 0xff, 0xff), 0.25f), NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            }

            const LaneData& ld = lanes[l];
            int range = ld.maxN - ld.minN + 1;
            float nh = std::min(6.f, std::max(1.2f, (bh - 3.f) / (float) range));
            float usable = bh - 3.f - nh;
            nvgSave(a.vg);
            nvgScissor(a.vg, rx, y0, rw, bh);

            for (int pass = 0; pass < 2; pass++) {
                nvgBeginPath(a.vg);
                for (const auto& n : ld.notes) {
                    if (n.t1 < t0w || n.t0 > t1w) continue;
                    bool playing = !mu && lk && n.t0 <= el && el < n.t1;
                    if (playing != (pass == 1)) continue;
                    float x0 = rx + (float) ((n.t0 - t0w) * pps);
                    float x1 = rx + (float) ((n.t1 - t0w) * pps);
                    float w = std::max(1.f, x1 - x0);
                    float yy = range > 1 ? y0 + 1.5f + usable * (float) (ld.maxN - n.note) / (float) (range - 1) : y0 + bh * 0.5f - nh * 0.5f;
                    nvgRect(a.vg, x0, yy, w, nh);
                }
                NVGcolor tcn = pvTrk(l);
                nvgFillColor(a.vg, pass == 1 ? nvgLerpRGBA(tcn, nvgRGB(0xff, 0xff, 0xff), 0.4f) : mu ? pvGrey(0xd6, 55) : nvgLerpRGBA(nvgRGB(0x3a, 0x3a, 0x3c), tcn, 0.8f + 0.2f * lv));
                nvgFill(a.vg);
            }
            nvgRestore(a.vg);
        }

        if (lk && lk->loopLen.load() > 0) {
            double ls = lsT, le = leT;
            float xs = rx + (float) ((ls - t0w) * pps), xe = rx + (float) ((le - t0w) * pps);
            float cx0 = std::max(rx, std::min(rx + rw, xs)), cx1 = std::max(rx, std::min(rx + rw, xe));
            if (cx1 > cx0) {
                nvgBeginPath(a.vg); nvgRect(a.vg, cx0, top, cx1 - cx0, avail);
                nvgFillColor(a.vg, pvAcc(38)); nvgFill(a.vg);
                nvgBeginPath(a.vg); nvgRect(a.vg, cx0, top, cx1 - cx0, 2.f); nvgRect(a.vg, cx0, top + avail - 2.f, cx1 - cx0, 2.f);
                nvgFillColor(a.vg, pvAcc(230)); nvgFill(a.vg);
                if (cx1 - cx0 > 30.f) text(a, cx0 + 4.f, top + 4.f, "LOOP", 7.f, pvAcc(230), NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            }
            nvgFillColor(a.vg, nvgRGBA(0, 0, 0, 120));
            nvgBeginPath(a.vg); nvgRect(a.vg, rx, top, cx0 - rx, avail); nvgFill(a.vg);
            nvgBeginPath(a.vg); nvgRect(a.vg, cx1, top, rx + rw - cx1, avail); nvgFill(a.vg);
            nvgStrokeWidth(a.vg, 1.5f); nvgStrokeColor(a.vg, pvAcc(230));
            if (xs >= rx && xs <= rx + rw) { nvgBeginPath(a.vg); nvgMoveTo(a.vg, xs, top); nvgLineTo(a.vg, xs, top + avail); nvgStroke(a.vg); }
            if (xe >= rx && xe <= rx + rw) { nvgBeginPath(a.vg); nvgMoveTo(a.vg, xe, top); nvgLineTo(a.vg, xe, top + avail); nvgStroke(a.vg); }
        }

        nvgBeginPath(a.vg); nvgMoveTo(a.vg, phx, top); nvgLineTo(a.vg, phx, top + avail);
        nvgStrokeWidth(a.vg, 1.2f); nvgStrokeColor(a.vg, pvGrey(0xff, 230)); nvgStroke(a.vg);
        char zt[16];
        if (std::fabs(zb - std::round(zb)) < 0.05) snprintf(zt, sizeof zt, "%d BAR%s", (int) std::round(zb), std::round(zb) == 1.0 ? "" : "S");
        else snprintf(zt, sizeof zt, "%.1f BARS", zb);
        float zf = std::max(0.f, std::min(1.f, (float) (2.0 - (system::getTime() - zoomT))));
        text(a, W - PAD - 2.f, top + 2.f, zt, zf > 0.f ? 9.f : 7.f, nvgLerpRGBA(pvGrey(0x9a), pvGrey(0xff), zf), NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
    }

    void drawInfo(const DrawArgs& a, PlayerLink* lk, float W, float H) {
        NVGcolor amb = pvGrey(0xd6), dim = pvGrey(0x9a);
        std::string lab = lk && !label.empty() ? label : "NO FILE";
        if (lab.size() > 44) lab = lab.substr(0, 43) + "~";
        text(a, PAD + 2.f, 3.f, lab, 11.f, amb, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);

        double len = length;
        int bt = lk ? lk->barsTotal.load() : 0, bn = lk ? lk->barNow.load() : 0;
        double el = lk ? lk->elapsed.load() : 0.0;
        char b[96];
        snprintf(b, sizeof b, "%.0f BPM   %d BARS   %d:%02d", bpm, bt, (int) (len / 60.0), (int) std::fmod(len, 60.0));
        text(a, PAD + 2.f, 17.f, b, 9.f, dim, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        bool run = lk && lk->running.load();
        snprintf(b, sizeof b, "%s  BAR %d/%d   %d:%02d", run ? "PLAY" : "STOP", bn, bt, (int) (el / 60.0), (int) std::fmod(el, 60.0));
        text(a, W - PAD - 2.f, 16.f, b, 10.f, run ? amb : dim, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);

        {
            int tb = std::max(4, bt * 4);
            int ls = lk ? lk->loopStart.load() : 0, ll = lk ? lk->loopLen.load() : 0;
            bool act = ll > 0 && !(ls == 0 && ls + ll >= tb);
            float sx = loopX0(), sw = loopW(W), sy = LOOP_Y, sh = LOOP_H;
            text(a, PAD + 2.f, sy + sh * 0.5f, "LOOP", 8.f, dim, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgBeginPath(a.vg); nvgRoundedRect(a.vg, sx, sy, sw, sh, 2.f); nvgFillColor(a.vg, PV_OFF); nvgFill(a.vg);
            float bw = sw / (float) tb;
            if (act) {
                nvgBeginPath(a.vg); nvgRoundedRect(a.vg, sx + bw * (float) ls, sy, bw * (float) std::min(ll, tb - ls), sh, 2.f);
                nvgFillColor(a.vg, pvAcc(230)); nvgFill(a.vg);
            }
            if (bt > 0) {
                nvgBeginPath(a.vg);
                for (int k = 1; k < tb; k++) {
                    bool bar = (k % 4) == 0;
                    if (bar ? (bw * 4.f < 2.f && (k / 4) % 4) : bw < 3.f) continue;
                    nvgMoveTo(a.vg, sx + bw * (float) k, bar ? sy : sy + sh * 0.45f); nvgLineTo(a.vg, sx + bw * (float) k, sy + sh);
                }
                nvgStrokeWidth(a.vg, 0.6f); nvgStrokeColor(a.vg, nvgRGBA(0x0f, 0x0f, 0x10, 200)); nvgStroke(a.vg);
                double pos = lk ? lk->elapsed.load() : 0.0;
                float px = sx + sw * (float) std::min(1.0, pos / std::max(1e-3, length));
                nvgBeginPath(a.vg); nvgMoveTo(a.vg, px, sy - 1.f); nvgLineTo(a.vg, px, sy + sh + 1.f);
                nvgStrokeWidth(a.vg, 1.4f); nvgStrokeColor(a.vg, pvGrey(0xff, 240)); nvgStroke(a.vg);
            }

            char lb[64];
            if (bt == 0) snprintf(lb, sizeof lb, "DRAG OVER THE SONG TO LOOP");
            else if (act) {
                int n = std::min(ll, tb - ls);
                char ln[24];
                if (n % 4 == 0) snprintf(ln, sizeof ln, "%d BAR%s", n / 4, n == 4 ? "" : "S");
                else snprintf(ln, sizeof ln, "%d BEAT%s", n, n == 1 ? "" : "S");
                snprintf(lb, sizeof lb, "BAR %d.%d  %s", ls / 4 + 1, ls % 4 + 1, ln);
            } else snprintf(lb, sizeof lb, "WHOLE SONG  (%d BARS)", bt);
            text(a, PAD + 2.f, BTN_Y + BTN_H * 0.5f, lb, 9.f, act ? pvAcc() : dim, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            static const char* bn2[NBTN] = {"-", "+", "FULL"};
            for (int i = 0; i < NBTN; i++) {
                float bx = btnX(W, i), bwid = btnW(i);
                bool on3 = (i == 2 && !act);
                nvgBeginPath(a.vg); nvgRect(a.vg, bx, BTN_Y, bwid, BTN_H);
                nvgFillColor(a.vg, on3 ? pvAcc() : PV_OFF); nvgFill(a.vg);
                text(a, bx + bwid * 0.5f, BTN_Y + BTN_H * 0.5f, bn2[i], 8.f, on3 ? PV_INK : amb, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            }

            static const char* pl[NPRE] = {"1 BEAT", "2 BEATS", "3 BEATS", "1 BAR", "2 BARS", "4 BARS", "8 BARS", "16 BARS", "32 BARS"};
            for (int i = 0; i < NPRE; i++) {
                float px2 = preX(W, i), pw = preW(W);
                bool cur = act && ll == presetBeats(i);

                NVGcolor rc = nztRampCol(i / float(NPRE - 1));
                nvgBeginPath(a.vg); nvgRect(a.vg, px2, PRE_Y, pw, PRE_H);
                nvgFillColor(a.vg, cur ? nvgLerpRGBA(rc, nvgRGB(0xff, 0xff, 0xff), 0.15f) : nvgLerpRGBA(nvgRGB(0x2e, 0x2e, 0x30), rc, 0.28f)); nvgFill(a.vg);
                text(a, px2 + pw * 0.5f, PRE_Y + PRE_H * 0.5f, pl[i], 7.f, cur ? (i < 4 ? PV_INK : nvgRGB(0xff, 0xf4, 0xe8)) : nvgLerpRGBA(rc, nvgRGB(0xff, 0xff, 0xff), 0.2f), NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            }
        }

        float cw = (W - 2.f * PAD) / 8.f, ch = 24.f, y0 = H - 2.f * ch - PAD - 2.f;
        for (int l = 0; l < 16; l++) {
            const float lv = std::min(1.f, lvl[l]);
            float x = PAD + cw * (float) (l % 8), y = y0 + ch * (float) (l / 8);
            bool used = lanes[l].has;
            bool hid = (hidden >> l) & 1u;
            bool mu = used && (((lk ? lk->muteMask.load() : 0u) >> l) & 1u);

            NVGcolor tc = pvTrk(l);
            NVGcolor soft = nvgLerpRGBA(nvgRGB(0x2e, 0x2e, 0x30), tc, 0.28f), hot = nvgLerpRGBA(tc, nvgRGB(0xff, 0xff, 0xff), 0.15f);
            nvgBeginPath(a.vg); nvgRect(a.vg, x + 1.f, y + 1.f, cw - 2.f, ch - 2.f);
            nvgFillColor(a.vg, mu ? pvGrey(0x1e) : used && !hid ? nvgLerpRGBA(soft, hot, lv) : PV_OFF);
            nvgFill(a.vg);
            const bool inkOn = used && !mu && !hid && lv > 0.55f;
            const NVGcolor tAmb = (used && !mu && !hid && !inkOn) ? nvgLerpRGBA(tc, nvgRGB(0xff, 0xff, 0xff), 0.2f) : amb;
            if (!used) {
                snprintf(b, sizeof b, "%02d", l + 1);
                text(a, x + cw * 0.5f, y + ch * 0.5f, b, 9.f, dim, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                continue;
            }
            snprintf(b, sizeof b, "%02d", l + 1);
            text(a, x + 4.f, y + 4.f, b, 9.f, mu || hid ? pvGrey(0x6e) : inkOn ? PV_INK : tAmb, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
            if (mu) text(a, x + cw - 4.f, y + 4.f, "M", 8.f, dim, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
            std::string nm = l < (int) names.size() ? names[l] : "";
            if (nm.size() > 8) nm = nm.substr(0, 8);
            text(a, x + 4.f, y + 15.f, nm, 7.f, mu || hid ? pvGrey(0x6e) : inkOn ? PV_INK : dim, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }
    }

    void drawLayer(const DrawArgs& a, int layer) override {
        if (layer != 1) return;
        float W = box.size.x, H = box.size.y;
        PlayerLink* lk = module ? module->link() : nullptr;
        smooth(lk);
        if (lk) refresh(lk);
        else if (module) { seenVersion = 0xffffffffu; for (auto& l : lanes) { l.notes.clear(); l.has = false; } label.clear(); }
        if (isRoll) drawRoll(a, lk, W, H); else drawInfo(a, lk, W, H);

    }

    bool isRoll = true;
    PlayerViewDisplay* peer = nullptr;

    void onButton(const event::Button& e) override {
        if (e.action != GLFW_PRESS) return;
        PlayerViewDisplay* roll = isRoll ? this : peer;
        if (!roll) return;
        if (isRoll) {
            if (e.button != GLFW_MOUSE_BUTTON_LEFT) return;
            static const float ZP[5] = {2.f, 4.f, 8.f, 16.f, 32.f};
            float nz = ZP[0];
            for (float z : ZP) if (z > roll->zoomBars + 0.01f) { nz = z; break; }
            roll->zoomBars = nz; roll->zoomT = system::getTime();
            e.consume(this);
            return;
        }
        PlayerLink* lk = module ? module->link() : nullptr;
        float W = box.size.x, H = box.size.y;
        int bt = lk ? lk->barsTotal.load() : 0;

        int tb = bt * 4;
        if (lk && bt > 0) {
            bool inStrip = e.pos.x >= loopX0() && e.pos.x <= loopX0() + loopW(W) && e.pos.y >= LOOP_Y - 2.f && e.pos.y <= LOOP_Y + LOOP_H + 2.f;
            if (inStrip) {
                if (e.button == GLFW_MOUSE_BUTTON_RIGHT) { applyLoop(lk, 0, 0, tb); e.consume(this); return; }
                if (e.button == GLFW_MOUSE_BUTTON_LEFT) {
                    int u = snapUnit(tb);
                    anchorBar = beatAtX(e.pos.x, tb) / u * u; dragX = e.pos.x; dragLoop = true; dragMoved = false;
                    int len = std::max(1, std::min(std::min(lastLen, MAXLOOP), tb));
                    applyLoop(lk, std::min(beatAtX(e.pos.x, tb) / len * len, tb - len), len, tb);
                    e.consume(this); return;
                }
            }
            int ls = lk->loopStart.load(), ll = lk->loopLen.load();
            bool act = ll > 0 && !(ls == 0 && ls + ll >= tb);
            int ns = act ? ls : std::max(0, std::min(tb - 1, (lk->barNow.load() - 1) * 4));
            if (e.button == GLFW_MOUSE_BUTTON_LEFT && e.pos.y >= BTN_Y && e.pos.y <= BTN_Y + BTN_H) {
                for (int i = 0; i < NBTN; i++) {
                    if (e.pos.x < btnX(W, i) || e.pos.x > btnX(W, i) + btnW(i)) continue;
                    int cur = act ? ll : std::min(tb, 4), nl = cur;
                    if (i == 2) nl = 0;
                    else if (i == 0) nl = std::max(1, cur - 1);
                    else nl = std::min(MAXLOOP, std::min(tb, cur + 1));
                    if (nl > 0 && ns + nl > tb) ns = std::max(0, tb - nl);
                    applyLoop(lk, ns, nl, tb);
                    e.consume(this); return;
                }
            }
            if (e.button == GLFW_MOUSE_BUTTON_LEFT && e.pos.y >= PRE_Y && e.pos.y <= PRE_Y + PRE_H) {
                for (int i = 0; i < NPRE; i++) {
                    if (e.pos.x < preX(W, i) || e.pos.x > preX(W, i) + preW(W)) continue;
                    int nl = std::min(presetBeats(i), tb);
                    if (act && ll == nl) nl = 0;
                    if (nl > 0 && ns + nl > tb) ns = std::max(0, tb - nl);
                    applyLoop(lk, ns, nl, tb);
                    e.consume(this); return;
                }
            }
        }

        float cw = (W - 2.f * PAD) / 8.f, ch = 24.f, y0 = H - 2.f * ch - PAD - 2.f;
        int col = (int) ((e.pos.x - PAD) / cw), row = (int) ((e.pos.y - y0) / ch);
        if (e.pos.x < PAD || col < 0 || col > 7 || row < 0 || row > 1) return;
        int l = row * 8 + col;
        if (e.button == GLFW_MOUSE_BUTTON_RIGHT) {
            roll->hidden ^= (1u << l);
            hidden = roll->hidden;
        } else if (e.button == GLFW_MOUSE_BUTTON_LEFT && lk && roll->lanes[l].has) {
            if (e.mods & GLFW_MOD_SHIFT) {
                uint32_t used = 0;
                for (int k = 0; k < 16; k++) if (roll->lanes[k].has) used |= 1u << k;
                uint32_t others = used & ~(1u << l);
                lk->muteMask = (lk->muteMask.load() == others) ? 0u : others;
            } else {
                lk->muteMask ^= (1u << l);
            }
        } else return;
        e.consume(this);
    }

    void onHoverScroll(const event::HoverScroll& e) override {
        if (isRoll) {
            if (e.scrollDelta.y == 0.f) return;
            zoomBars = std::max(1.f, std::min(64.f, zoomBars * (e.scrollDelta.y > 0 ? 0.8f : 1.25f)));
            zoomT = system::getTime();
            e.consume(this);
            return;
        }
        if (!module) return;
        PlayerLink* lk = module->link();
        int bt = lk ? lk->barsTotal.load() : 0, tb = bt * 4;
        float W = box.size.x;
        if (!lk || bt <= 0 || e.pos.x < loopX0() || e.pos.x > loopX0() + loopW(W) || e.pos.y < LOOP_Y - 3.f || e.pos.y > LOOP_Y + LOOP_H + 3.f) return;
        int step = e.scrollDelta.y > 0 ? -1 : 1;
        int ls = lk->loopStart.load(), ll = lk->loopLen.load();
        bool act = ll > 0 && !(ls == 0 && ls + ll >= tb);
        if (!act) { int b0 = std::max(0, std::min(tb - 1, (lk->barNow.load() - 1) * 4)); applyLoop(lk, b0, std::min(4, tb - b0), tb); }
        else if (APP->window->getMods() & GLFW_MOD_SHIFT) applyLoop(lk, std::max(0, std::min(tb - ll, ls - step)), ll, tb);
        else {
            int nl = std::max(1, std::min(std::min(MAXLOOP, tb), ll - step));
            int ns = ls; if (ns + nl > tb) ns = std::max(0, tb - nl);
            applyLoop(lk, ns, nl, tb);
        }
        e.consume(this);
    }
    void onDragStart(const event::DragStart& e) override {
        if (!dragLoop) return;
    }
    void onDragMove(const event::DragMove& e) override {
        if (!dragLoop) return;
        PlayerLink* lk = module ? module->link() : nullptr;
        int bt = lk ? lk->barsTotal.load() : 0, tb = bt * 4;
        if (!lk || bt <= 0) return;
        dragX += e.mouseDelta.x / getAbsoluteZoom();
        int u = snapUnit(tb);
        int c = beatAtX(dragX, tb) / u * u;
        if (!dragMoved && c == anchorBar) return;
        dragMoved = true;
        int st = std::min(anchorBar, c), len = std::abs(c - anchorBar) + u;
        if (len > MAXLOOP) { len = MAXLOOP; st = c < anchorBar ? anchorBar + u - MAXLOOP : anchorBar; }
        applyLoop(lk, st, len, tb);
    }
    void onDragEnd(const event::DragEnd& e) override { dragLoop = false; }
    void step() override {
        TransparentWidget::step();
        if (!isRoll && peer) hidden = peer->hidden;
    }
};

constexpr float PlayerViewDisplay::PAD;
constexpr int PlayerViewDisplay::NBTN;
constexpr int PlayerViewDisplay::NPRE;
constexpr float PlayerViewDisplay::PRE_Y;
constexpr float PlayerViewDisplay::PRE_H;
constexpr int PlayerViewDisplay::MAXLOOP;
constexpr float PlayerViewDisplay::LOOP_Y;
constexpr float PlayerViewDisplay::LOOP_H;
constexpr float PlayerViewDisplay::BTN_Y;
constexpr float PlayerViewDisplay::BTN_H;

struct PVScreen : widget::Widget {
    void drawLayer(const DrawArgs& args, int layer) override {
        NztKeepDark keepDark;
        if (layer == 1) {
            nvgBeginPath(args.vg);
            nvgRoundedRect(args.vg, 0.f, 0.f, box.size.x, box.size.y, 2.f);
            nvgFillColor(args.vg, PV_DISP);
            nvgFill(args.vg);
        }
        widget::Widget::drawLayer(args, layer);
    }
};

struct SynTHBloKPlayerViewWidget : ModuleWidget {
    SynTHBloKPlayerViewWidget(SynTHBloKPlayerView* module) {
        setModule(module);
        setPanel(APP->window->loadSvg(asset::plugin(pluginInstance, "res/SynTHBloKPlayerView.svg")));
        using namespace rack::componentlibrary;

        addStdScrews(this);
        addNztFooter(this);
        addLightSwap(this, "res/SynTHBloKPlayerView.svg");
        addChild(PVTitle::create("MIDI +", "EXPANSION MODULE"));

        auto* screen = new PVScreen;
        screen->box.pos = mm2px(Vec(PVL::D1[0], PVL::D1[1]));
        screen->box.size = mm2px(Vec(PVL::D1[2], PVL::D2[1] + PVL::D2[3] - PVL::D1[1]));

        auto* roll = new PlayerViewDisplay();
        roll->module = module; roll->isRoll = true;
        roll->box.pos = Vec(0.f, 0.f);
        roll->box.size = mm2px(Vec(PVL::D1[2], PVL::D1[3]));
        screen->addChild(roll);

        auto* info = new PlayerViewDisplay();
        info->module = module; info->isRoll = false; info->peer = roll;
        info->box.pos = mm2px(Vec(PVL::D2[0] - PVL::D1[0], PVL::D2[1] - PVL::D1[1]));
        info->box.size = mm2px(Vec(PVL::D2[2], PVL::D2[3]));
        screen->addChild(info);
        mixlook::fsAddScreen(this, screen);
        roll->peer = info;
    }

    void appendContextMenu(Menu* menu) override {
        addLightMenu(menu, module);
        menu->addChild(new MenuSeparator);
        menu->addChild(createMenuLabel("NOTES: mouse wheel = zoom 1-64 bars, click = 2/4/8/16/32 bars"));
        menu->addChild(createMenuLabel("Track chip: click = mute, shift-click = solo, right-click = hide"));
        menu->addChild(createMenuLabel("LOOP: drag the bar or tap a length"));
    }
};

Model* modelSynTHBloKPlayerView = createModel<WithLight<SynTHBloKPlayerView>, SynTHBloKPlayerViewWidget>("PlayerView");
