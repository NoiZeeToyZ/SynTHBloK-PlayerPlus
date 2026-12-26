#include "plugin.hpp"
#include "BoldFont.hpp"
#include "MidiFile.hpp"
#include "PlayerLink.hpp"
#include "OledUi.hpp"
#include "NztSoftKey.hpp"
#define NZT_SOFT_KEYS
#include "NztSafeBox.h"
#include <thread>
#include <osdialog.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <fstream>
#include <iterator>
#include <sys/stat.h>
#include <string>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <vector>
#include <chrono>
#include <ctime>

using synthblok::MidiSong;

namespace {
const int MAXL = 16;

double fileMTime(const std::string& path) {
#if defined ARCH_WIN
    struct _stat64 st;
    if (_wstat64(string::UTF8toUTF16(path).c_str(), &st) != 0) return 0.0;
    return (double) st.st_mtime;
#else
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return 0.0;
    return (double) st.st_mtime;
#endif
}
std::string baseName(const std::string& p) {
    size_t k = p.find_last_of("/\\");
    return k == std::string::npos ? p : p.substr(k + 1);
}
}

static const float LED_COL_RGB[5][3] = {
    {1.00f, 0.90f, 0.40f},
    {1.00f, 0.72f, 0.00f},
    {1.00f, 0.48f, 0.00f},
    {1.00f, 0.12f, 0.02f},
    {0.55f, 0.00f, 0.00f},
};
static inline int ledCol(int i) {
    static const int top[5] = {1, 3, 0, 2, 4};
    if (i < 5) return top[i];
    if (i == 56) return 1;
    if (i < 8) return (i - 5 == 0) ? 4 : (i - 5 == 1 ? 3 : 2);
    int c = (i - 8) % 3;
    return c == 0 ? 4 : (c == 1 ? 3 : 2);
}

struct FireYellowLight : GrayModuleLightWidget { FireYellowLight() { addBaseColor(nvgRGB(0xff, 0xc8, 0x64)); } };
struct FireRedLight   : GrayModuleLightWidget { FireRedLight()   { addBaseColor(nvgRGB(0xff, 0xc8, 0x64)); } };
struct FireDeepLight  : GrayModuleLightWidget { FireDeepLight()  { addBaseColor(nvgRGB(0xff, 0xc8, 0x64)); } };

struct SynTHBloKPlayer : Module, PlayerLinkProvider {
    std::shared_ptr<PlayerLink> link = std::make_shared<PlayerLink>();
    PlayerLink* playerLink() override { return link.get(); }

    enum ParamId { RUN_PARAM, RESET_PARAM, LOOP_PARAM, SPEED_PARAM, TRANSPOSE_PARAM, BPM_PARAM, PARAMS_LEN };
    enum InputId { RUN_INPUT, RESET_INPUT, SPEED_INPUT, INPUTS_LEN };
    enum OutputId { PITCH_OUTPUT, GATE_OUTPUT, VEL_OUTPUT, CLOCK_OUTPUT, RESET_OUTPUT, EOC_OUTPUT,
                    ENUMS(TRK_PITCH_OUTPUT, 16), ENUMS(TRK_GATE_OUTPUT, 16), ENUMS(TRK_VEL_OUTPUT, 16), OUTPUTS_LEN };
    enum LightId { RUN_LIGHT, RESET_LIGHT, LOOP_LIGHT, ENUMS(LED_LIGHT, 57 * 3), LIGHTS_LEN };

    std::mutex mu;
    std::shared_ptr<MidiSong> pending;
    std::atomic<bool> hasPending{false};
    std::string filePath, watchDir, status = "No file loaded";
    struct Part { std::shared_ptr<MidiSong> song; std::string path; int start; };
    std::vector<Part> parts;
    std::atomic<uint32_t> slotMask{0};
    std::string fileLabel;
    std::string notice; double noticeUntil = 0.0;
    bool autoPlay = false;
    struct ScriptBox {
        std::mutex m;
        std::string code, name = "pasted script", status = "PASTE A SCRIPT", detail = "safe box: notes only";
        int state = 0;
        bool busy = false, ready = false;
        std::vector<uint8_t> midi;
        std::string midiName;
    };
    std::shared_ptr<ScriptBox> sbox = std::make_shared<ScriptBox>();
    std::atomic<bool> scriptView{false};
    std::atomic<int> scriptScroll{0};
    std::vector<uint8_t> scriptMidi;
    std::string scriptMidiName;
    std::atomic<bool> spreadScript{true};
    std::vector<std::string> laneNamesUi;
    std::vector<double> clockUi;
    int lanesUi = 0;
    double lengthUi = 0.0, bpmUi = 120.0;

    std::shared_ptr<MidiSong> song;
    size_t evIdx = 0, clkIdx = 0;
    double playhead = 0.0;
    bool running = false;

    int clkInPpq = 4, clkOutPpq = 4;
    dsp::SchmittTrigger clkInTrig;
    float sinceEdge = 1e9f, extPeriod = 0.f;
    long lastClkK = -1;
    float bpmRestore = -1.f; double bpmRestoreUntil = 0.0;
    double stPos = 0.0, edgeTick = -1.0;
    std::atomic<float> bpmNow{120.f};
    std::atomic<bool> extClk{false};
    int lastLoopStart = 0, lastLoopLen = 0;
    dsp::BooleanTrigger resetBtn;
    dsp::SchmittTrigger runIn, resetIn;
    dsp::PulseGenerator clkPulse, rstPulse, eocPulse;
    uint8_t stackNote[MAXL][16], stackVel[MAXL][16];
    int stackN[MAXL] = {0};
    int retrig[MAXL] = {0};
    float outPitch[MAXL] = {0}, outVel[MAXL] = {0};
    float ledVal[57] = {0};
    bool hit[MAXL] = {false};
    int ledDiv = 0;
    std::atomic<float> loopPos{0.f};
    std::atomic<float> elapsedUi{0.f};
    std::atomic<int> barNow{0}, barsTotal{0};
    std::atomic<float> playPos{0.f};
    std::atomic<uint32_t> activeMask{0};

    SynTHBloKPlayer() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
        configSwitch(RUN_PARAM, 0.f, 1.f, 0.f, "Run", {"Stopped", "Running"});
        configButton(RESET_PARAM, "Restart from the beginning");
        configSwitch(LOOP_PARAM, 0.f, 1.f, 1.f, "Loop", {"Off", "On"});
        configParam(SPEED_PARAM, 0.25f, 2.f, 1.f, "Speed (unused: tempo is the BPM knob)", "x");
        configParam(BPM_PARAM, 30.f, 300.f, 120.f, "Tempo (follows the loaded file; an external clock overrides it)", " BPM", 0.f, 1.f, 0.f);
        configParam(TRANSPOSE_PARAM, -24.f, 24.f, 0.f, "Transpose", " semitones");
        paramQuantities[TRANSPOSE_PARAM]->snapEnabled = true;
        configInput(RUN_INPUT, "Run toggle (trigger)");
        configInput(RESET_INPUT, "Reset (trigger)");
        configInput(SPEED_INPUT, "Clock in (tempo follows the pulses and the BPM knob is bypassed; set pulses per beat in the menu)");
        configOutput(PITCH_OUTPUT, "Pitch, one channel per track (1 V/oct, C4 = 0 V)");
        configOutput(GATE_OUTPUT, "Gate, one channel per track");
        configOutput(VEL_OUTPUT, "Velocity 0-10 V, one channel per track");
        configOutput(CLOCK_OUTPUT, "Clock out (pulses per beat set in the menu, 4 = 16ths)");
        configOutput(RESET_OUTPUT, "Pulse when the song restarts");
        configOutput(EOC_OUTPUT, "Pulse at the end of the song");
        for (int l = 0; l < 16; l++) {
            configOutput(TRK_PITCH_OUTPUT + l, string::f("Track %d pitch (1 V/oct, C4 = 0 V)", l + 1));
            configOutput(TRK_GATE_OUTPUT + l, string::f("Track %d gate", l + 1));
            configOutput(TRK_VEL_OUTPUT + l, string::f("Track %d velocity (0-10 V)", l + 1));
        }
        clearStacks();
    }

    void clearStacks() {
        for (int l = 0; l < MAXL; l++) { stackN[l] = 0; retrig[l] = 0; outPitch[l] = 0.f; outVel[l] = 0.f; }
    }

    static std::shared_ptr<MidiSong> mergeParts(const std::vector<Part>& ps, std::string& warn) {
        auto m = std::make_shared<MidiSong>();
        int top = 0; size_t longest = 0;
        for (size_t i = 0; i < ps.size(); i++) {
            const MidiSong& s = *ps[i].song;
            for (const auto& e : s.ev) {
                int l = (int) e.lane + ps[i].start;
                if (l >= MAXL) continue;
                synthblok::MidiNoteEvt c = e; c.lane = (uint8_t) l; m->ev.push_back(c);
            }
            for (int k = 0; k < s.lanes; k++) {
                int l = ps[i].start + k;
                if (l >= MAXL) { warn = "TRUNCATED TO 16 LANES"; break; }
                if ((int) m->laneNames.size() <= l) m->laneNames.resize(l + 1);
                std::string tn = k < (int) s.laneNames.size() ? s.laneNames[k] : "";
                std::string fn = s.name;
                for (const char* ex : {".mid", ".midi", ".MID", ".MIDI"}) {
                    size_t xl = std::strlen(ex);
                    if (fn.size() > xl && fn.compare(fn.size() - xl, xl, ex) == 0) { fn.erase(fn.size() - xl); break; }
                }
                bool generic = tn.empty() || tn.compare(0, 3, "Ch ") == 0 || tn.compare(0, 5, "Track") == 0;
                if (s.lanes == 1) m->laneNames[l] = fn;
                else m->laneNames[l] = generic ? fn + " " + tn : tn;
                top = std::max(top, l + 1);
            }
            if (s.length > ps[longest].song->length) longest = i;
        }
        m->lanes = top;
        m->laneNames.resize(top);
        m->length = ps[longest].song->length;
        m->clock = ps[longest].song->clock;
        m->bpm = ps[0].song->bpm; m->ppq = ps[0].song->ppq;
        std::stable_sort(m->ev.begin(), m->ev.end(), [](const synthblok::MidiNoteEvt& a, const synthblok::MidiNoteEvt& b) {
            if (a.t != b.t) return a.t < b.t;
            return (int) a.on < (int) b.on;
        });
        return m;
    }

    void updateLinkLocked() {
        std::lock_guard<std::mutex> lg(link->m);
        link->songs.clear(); link->starts.clear();
        for (auto& p : parts) { link->songs.push_back(p.song); link->starts.push_back(p.start); }
        link->clock = clockUi; link->laneNames = laneNamesUi; link->lanes = lanesUi; link->length = lengthUi; link->bpm = bpmUi;
        link->label = parts.empty() ? std::string() : (parts.size() > 1 ? fileLabel : parts[0].song->name);
        link->version++;
    }

    void rebuildLocked(const std::string& okText) {
        if (parts.empty()) {
            pending.reset(); filePath.clear(); fileLabel.clear(); laneNamesUi.clear(); clockUi.clear();
            lanesUi = 0; lengthUi = 0.0; bpmUi = 120.0; slotMask = 0; status = "No file loaded";
        } else {
            std::sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.start < b.start; });
            std::string warn;
            auto merged = mergeParts(parts, warn);
            pending = merged;
            fileLabel = parts.size() > 1 ? std::to_string(parts.size()) + " FILES " + baseName(parts[0].path) : "";
            clockUi = merged->clock; laneNamesUi = merged->laneNames; lanesUi = merged->lanes; lengthUi = merged->length; bpmUi = merged->bpm;
            uint32_t mk = 0;
            for (auto& p : parts) for (int k = 0; k < p.song->lanes; k++) if (p.start + k < MAXL) mk |= 1u << (p.start + k);
            slotMask = mk;
            status = !warn.empty() ? warn : okText;
        }
        link->loopStart = 0; link->loopLen = 0;
        updateLinkLocked();
        hasPending = true;
    }

    bool loadFile(const std::string& path, int startLane = 0, bool replaceAll = true) {
        std::vector<uint8_t> d = system::readFile(path);
        if (d.empty()) { std::lock_guard<std::mutex> g(mu); status = "Can't read " + baseName(path); return false; }
        auto s = std::make_shared<MidiSong>();
        std::string err;
        if (!synthblok::parseMidi(d.data(), d.size(), *s, err)) {
            std::lock_guard<std::mutex> g(mu); status = baseName(path) + ": " + err; return false;
        }
        s->name = baseName(path);
        startLane = clamp(startLane, 0, MAXL - 1);
        std::lock_guard<std::mutex> g(mu);
        if (replaceAll) parts.clear();
        else {
            int lo = startLane, hi = startLane + std::max(1, s->lanes);
            parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const Part& p) {
                return p.start < hi && p.start + std::max(1, p.song->lanes) > lo; }), parts.end());
        }
        parts.push_back({s, path, startLane});
        filePath = path;
        rebuildLocked(s->warn.empty() ? (parts.size() > 1 ? "Added" : "Loaded") : s->warn);
        return true;
    }

    bool loadBytes(const std::vector<uint8_t>& d, const std::string& name) {
        auto s = std::make_shared<MidiSong>();
        std::string err;
        if (d.empty() || !synthblok::parseMidi(d.data(), d.size(), *s, err)) {
            std::lock_guard<std::mutex> g(mu); status = name + ": " + err; return false;
        }
        s->name = name;
        if (spreadScript) synthblok::spreadSong(*s);
        std::lock_guard<std::mutex> g(mu);
        parts.clear();
        parts.push_back({s, "", 0});
        filePath = name;
        scriptMidi = d;
        scriptMidiName = name;
        rebuildLocked(s->warn.empty() ? "Loaded" : s->warn);
        return true;
    }

    int nextFreeLane() {
        std::lock_guard<std::mutex> g(mu);
        int top = 0;
        for (auto& p : parts) top = std::max(top, p.start + std::max(1, p.song->lanes));
        return std::min(top, MAXL - 1);
    }

    void removeSlot(int lane) {
        std::lock_guard<std::mutex> g(mu);
        parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const Part& p) {
            return lane >= p.start && lane < p.start + std::max(1, p.song->lanes); }), parts.end());
        if (!parts.empty()) filePath = parts.back().path;
        rebuildLocked("Removed");
    }

    void clearFile() {
        {
            std::lock_guard<std::mutex> g(mu);
            pending.reset(); filePath.clear(); parts.clear(); slotMask = 0; fileLabel.clear(); laneNamesUi.clear(); lanesUi = 0; lengthUi = 0.0; bpmUi = 120.0;
            status = "No file loaded"; notice.clear();
        }
        hasPending = true;
    }

    void releaseAll() {
        for (int l = 0; l < MAXL; l++) stackN[l] = 0;
    }

    bool loopRegion(double& t0, double& t1) {
        if (!song) return false;
        int len = link->loopLen.load();
        if (len <= 0) return false;
        auto& ck = song->clock;
        int beats = (int) ((ck.size() + 3) / 4);
        if (beats <= 0) return false;
        int s = std::max(0, std::min(beats - 1, link->loopStart.load()));
        int e = std::min(beats, s + len);
        if (e <= s || (s == 0 && e >= beats)) return false;
        t0 = (size_t) s * 4 < ck.size() ? ck[(size_t) s * 4] : 0.0;
        t1 = (size_t) e * 4 < ck.size() ? ck[(size_t) e * 4] : song->length;
        return t1 > t0 + 1e-3;
    }
    void seek(double t) {
        playhead = t; releaseAll(); lastClkK = -1;
        if (!song) { evIdx = 0; clkIdx = 0; return; }
        auto& ev = song->ev;
        evIdx = (size_t) (std::lower_bound(ev.begin(), ev.end(), t, [](const decltype(ev[0])& e, double v) { return e.t < v; }) - ev.begin());
        auto& ck = song->clock;
        clkIdx = (size_t) (std::lower_bound(ck.begin(), ck.end(), t) - ck.begin());
    }
    void restart(bool pulse) {
        double r0, r1;
        if (params[LOOP_PARAM].getValue() > 0.5f && loopRegion(r0, r1)) seek(r0);
        else { playhead = 0.0; evIdx = 0; clkIdx = 0; releaseAll(); lastClkK = -1; }
        if (pulse) rstPulse.trigger(1e-3f);
    }
    void noteOn(int l, uint8_t n, uint8_t v) {
        int& c = stackN[l];
        for (int k = 0; k < c; k++) if (stackNote[l][k] == n) {
            for (int j = k; j + 1 < c; j++) { stackNote[l][j] = stackNote[l][j+1]; stackVel[l][j] = stackVel[l][j+1]; }
            c--; break;
        }
        if (c >= 16) { for (int j = 0; j + 1 < c; j++) { stackNote[l][j] = stackNote[l][j+1]; stackVel[l][j] = stackVel[l][j+1]; } c--; }
        if (c > 0) retrig[l] = std::max(2, (int) std::ceil(0.001f * APP->engine->getSampleRate()));
        stackNote[l][c] = n; stackVel[l][c] = v; c++;
        hit[l] = true;
    }
    void noteOff(int l, uint8_t n) {
        int& c = stackN[l];
        for (int k = 0; k < c; k++) if (stackNote[l][k] == n) {
            for (int j = k; j + 1 < c; j++) { stackNote[l][j] = stackNote[l][j+1]; stackVel[l][j] = stackVel[l][j+1]; }
            c--; break;
        }
    }

    void process(const ProcessArgs& args) override {
        if (hasPending.load() && mu.try_lock()) {
            song = pending; pending.reset(); hasPending = false;
            if (song && song->bpm > 1.0) {
                float want = (bpmRestore > 0.f && system::getTime() < bpmRestoreUntil) ? bpmRestore : (float) song->bpm;
                params[BPM_PARAM].setValue(clamp(want, 30.f, 300.f));
            }
            bool ap = autoPlay;
            mu.unlock();
            restart(false);
            if (!song) { running = false; params[RUN_PARAM].setValue(0.f); }
            if (ap && song) { running = true; params[RUN_PARAM].setValue(1.f); }
        }

        bool runParam = params[RUN_PARAM].getValue() > 0.5f;
        bool runTrig = false;
        if (runIn.process(inputs[RUN_INPUT].getVoltage(), 0.1f, 2.f)) {
            runTrig = true;
            runParam = !runParam; params[RUN_PARAM].setValue(runParam ? 1.f : 0.f);
        }
        if (runParam != running) {
            running = runParam;
            if (!running) releaseAll();
        }
        bool doReset = resetIn.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 2.f);
        if (resetBtn.process(params[RESET_PARAM].getValue() > 0.5f)) doReset = true;
        if (doReset) restart(true);

        {
            int lsNow = link->loopStart.load(), llNow = link->loopLen.load();
            if (lsNow != lastLoopStart || llNow != lastLoopLen) {
                bool startMoved = lsNow != lastLoopStart || lastLoopLen <= 0;
                lastLoopStart = lsNow; lastLoopLen = llNow;
                if (llNow > 0) params[LOOP_PARAM].setValue(1.f);
                double r0, r1;
                if (params[LOOP_PARAM].getValue() > 0.5f && loopRegion(r0, r1) && (startMoved || playhead < r0 || playhead >= r1)) {
                    seek(r0); rstPulse.trigger(1e-3f);
                }
            }
        }

        float tempoNow = params[BPM_PARAM].getValue();
        bool clkEdge = false;
        {
            bool cin = inputs[SPEED_INPUT].isConnected();
            sinceEdge += args.sampleTime;
            if (cin && clkInTrig.process(inputs[SPEED_INPUT].getVoltage(), 0.1f, 2.f)) {
                clkEdge = true;
                if (edgeTick >= 0.0) edgeTick += 4.0 / (double) std::max(1, clkInPpq);
                if (sinceEdge > 1e-3f && sinceEdge < 2.f) {
                    float p = sinceEdge;
                    extPeriod = (extPeriod > 0.f && p > extPeriod * 0.5f && p < extPeriod * 2.f) ? extPeriod + (p - extPeriod) * 0.25f : p;
                }
                sinceEdge = 0.f;
            }
            if (!cin || sinceEdge > std::max(1.5f, extPeriod * 4.f)) { extPeriod = 0.f; edgeTick = -1.0; }
            bool ext = cin && extPeriod > 0.f;
            if (ext) tempoNow = clamp(60.f / (extPeriod * (float) std::max(1, clkInPpq)), 20.f, 400.f);
            extClk = ext; bpmNow = tempoNow;
        }
        int lanes = song ? std::min((int) song->lanes, MAXL) : 0;
        if (running && song) {
            float spd = tempoNow / (float) std::max(1.0, song->bpm);
            if (extClk.load() && extPeriod > 0.f) {
                double step = 4.0 / (double) std::max(1, clkInPpq);
                if (edgeTick < 0.0) edgeTick = stPos;
                double target = edgeTick + step * std::min(1.0, (double) sinceEdge / (double) extPeriod);
                double err = target - stPos;
                if (std::fabs(err) > 6.0 * step) edgeTick = stPos;
                else spd *= clamp((float) (1.0 + 0.5 * err / step), 0.5f, 2.f);
            } else edgeTick = -1.0;
            playhead += args.sampleTime * clamp(spd, 0.03f, 8.f);
            {
                double r0, r1;
                if (params[LOOP_PARAM].getValue() > 0.5f && loopRegion(r0, r1) && playhead >= r1) {
                    double over = std::fmod(playhead - r1, r1 - r0);
                    seek(r0); playhead = r0 + over;
                    rstPulse.trigger(1e-3f); eocPulse.trigger(1e-3f);
                }
            }
            auto& ev = song->ev;
            while (evIdx < ev.size() && ev[evIdx].t <= playhead) {
                auto& e = ev[evIdx++];
                if (e.lane >= MAXL) continue;
                if (e.on) noteOn(e.lane, e.note, e.vel); else noteOff(e.lane, e.note);
            }
            auto& ck = song->clock;
            while (clkIdx < ck.size() && ck[clkIdx] <= playhead) clkIdx++;
            if (clkIdx > 0) {
                double st = (double) (clkIdx - 1);
                if (clkIdx < ck.size() && ck[clkIdx] > ck[clkIdx - 1]) st += std::min(1.0, std::max(0.0, (playhead - ck[clkIdx - 1]) / (ck[clkIdx] - ck[clkIdx - 1])));
                stPos = st;
                long k = (long) std::floor(st * (double) clkOutPpq / 4.0);
                if (k > lastClkK) { clkPulse.trigger(2e-3f); lastClkK = k; }
            }
            if (playhead >= song->length) {
                eocPulse.trigger(1e-3f);
                if (params[LOOP_PARAM].getValue() > 0.5f) {
                    playhead -= song->length; evIdx = 0; clkIdx = 0; releaseAll(); rstPulse.trigger(1e-3f);
                } else {
                    running = false; params[RUN_PARAM].setValue(0.f); releaseAll();
                    playhead = song->length;
                }
            }
        }

        float trans = params[TRANSPOSE_PARAM].getValue();
        int chans = std::max(1, lanes);
        outputs[PITCH_OUTPUT].setChannels(chans);
        outputs[GATE_OUTPUT].setChannels(chans);
        outputs[VEL_OUTPUT].setChannels(chans);
        uint32_t mask = 0;
        const uint32_t mm = link->muteMask.load();
        for (int l = 0; l < chans; l++) {
            bool on = (l < lanes) && stackN[l] > 0 && !((mm >> l) & 1u);
            if (on) {
                int top = stackN[l] - 1;
                outPitch[l] = ((float) stackNote[l][top] + trans - 60.f) / 12.f;
                outVel[l] = stackVel[l][top] / 127.f * 10.f;
            }
            bool gate = on;
            if (retrig[l] > 0) { retrig[l]--; gate = false; }
            if (gate) mask |= (1u << l);
            outputs[PITCH_OUTPUT].setVoltage(outPitch[l], l);
            outputs[GATE_OUTPUT].setVoltage(gate ? 10.f : 0.f, l);
            outputs[VEL_OUTPUT].setVoltage(on ? outVel[l] : 0.f, l);
        }
        for (int l = 0; l < MAXL; l++) {
            bool used = l < lanes;
            bool on = used && stackN[l] > 0 && !((mm >> l) & 1u);
            bool gate = on && retrig[l] <= 0;
            outputs[TRK_PITCH_OUTPUT + l].setVoltage(used ? outPitch[l] : 0.f);
            outputs[TRK_GATE_OUTPUT + l].setVoltage(gate ? 10.f : 0.f);
            outputs[TRK_VEL_OUTPUT + l].setVoltage(on ? outVel[l] : 0.f);
            link->pitchNow[l] = outPitch[l];
        }
        activeMask = mask;
        link->activeMask = mask;
        outputs[CLOCK_OUTPUT].setVoltage(clkPulse.process(args.sampleTime) ? 10.f : 0.f);
        outputs[RESET_OUTPUT].setVoltage(rstPulse.process(args.sampleTime) ? 10.f : 0.f);
        outputs[EOC_OUTPUT].setVoltage(eocPulse.process(args.sampleTime) ? 10.f : 0.f);

        {
            float decay = std::exp(-args.sampleTime / 0.09f);
            auto up = [&](int i, float target) { ledVal[i] = std::max(ledVal[i] * decay, target); };
            up(0, runTrig ? 1.f : 0.f);
            up(1, doReset ? 1.f : 0.f);
            up(2, outputs[CLOCK_OUTPUT].getVoltage() > 1.f ? 1.f : 0.f);
            up(3, outputs[RESET_OUTPUT].getVoltage() > 1.f ? 1.f : 0.f);
            up(4, outputs[EOC_OUTPUT].getVoltage() > 1.f ? 1.f : 0.f);
            float anyHit = 0.f, anyGate = 0.f, maxVel = 0.f;
            for (int l = 0; l < MAXL; l++) {
                bool used = l < lanes;
                bool on = used && stackN[l] > 0 && !((mm >> l) & 1u);
                bool gate = on && retrig[l] <= 0;
                float v = on ? outVel[l] / 10.f : 0.f;
                if ((mm >> l) & 1u) hit[l] = false;
                up(8 + l * 3 + 0, hit[l] ? 1.f : 0.f);
                up(8 + l * 3 + 1, gate ? 1.f : 0.f);
                up(8 + l * 3 + 2, v);
                if (hit[l]) anyHit = 1.f;
                if (gate) anyGate = 1.f;
                maxVel = std::max(maxVel, v);
                hit[l] = false;
            }
            up(56, clkEdge ? 1.f : 0.f);
            up(5, anyHit); up(6, anyGate); up(7, maxVel);
            if (++ledDiv >= 32) {
                ledDiv = 0;
                for (int i = 0; i < 57; i++) {
                    float b = ledVal[i];
                    const float* c = LED_COL_RGB[ledCol(i)];
                    const float k = 0.8f;
                    lights[LED_LIGHT + i * 3 + 0].setBrightness(b * c[0] * k);
                    lights[LED_LIGHT + i * 3 + 1].setBrightness(b * c[1] * k);
                    lights[LED_LIGHT + i * 3 + 2].setBrightness(b * c[2] * k);
                }
            }
        }

        playPos = (song && song->length > 0.0) ? (float) std::min(1.0, playhead / song->length) : 0.f;
        if (song && !song->clock.empty()) {
            auto& ck = song->clock;
            double steps = 0.0;
            if (clkIdx > 0) {
                steps = (double) (clkIdx - 1);
                if (clkIdx < ck.size() && ck[clkIdx] > ck[clkIdx - 1])
                    steps += std::min(1.0, std::max(0.0, (playhead - ck[clkIdx - 1]) / (ck[clkIdx] - ck[clkIdx - 1])));
            }
            loopPos = (float) (std::fmod(steps, 64.0) / 64.0);
            barNow = (int) (steps / 16.0) + 1;
            barsTotal = (int) ((ck.size() + 15) / 16);
            elapsedUi = (float) playhead;
        } else { loopPos = 0.f; barNow = 0; barsTotal = 0; elapsedUi = 0.f; }
        link->playPos = playPos.load(); link->elapsed = elapsedUi.load(); link->barNow = barNow.load(); link->barsTotal = barsTotal.load(); link->running = running;
        lights[RUN_LIGHT].setBrightness(running ? 1.f : 0.f);
        lights[LOOP_LIGHT].setBrightness(params[LOOP_PARAM].getValue() > 0.5f ? 1.f : 0.f);
        lights[RESET_LIGHT].setSmoothBrightness(doReset ? 1.f : 0.f, args.sampleTime);
    }

    json_t* dataToJson() override {
        json_t* r = json_object();
        std::lock_guard<std::mutex> g(mu);
        json_object_set_new(r, "file", json_string(filePath.c_str()));
        json_t* fa = json_array();
        bool hasScript = false;
        for (auto& pp : parts) {
            if (pp.path.empty()) { hasScript = true; continue; }
            json_t* o = json_object();
            json_object_set_new(o, "path", json_string(pp.path.c_str()));
            json_object_set_new(o, "start", json_integer(pp.start));
            json_array_append_new(fa, o);
        }
        json_object_set_new(r, "files", fa);
        json_object_set_new(r, "spreadScript", json_boolean(spreadScript));
        if (hasScript && !scriptMidi.empty() && scriptMidi.size() < (8u << 20)) {
            json_object_set_new(r, "scriptMidi", json_string(string::toBase64(scriptMidi.data(), scriptMidi.size()).c_str()));
            json_object_set_new(r, "scriptMidiName", json_string(scriptMidiName.c_str()));
        }
        {
            std::lock_guard<std::mutex> g(sbox->m);
            if (!sbox->code.empty() && sbox->code.size() < (1u << 20)) json_object_set_new(r, "script", json_string(sbox->code.c_str()));
        }
        json_object_set_new(r, "scriptView", json_boolean(scriptView.load()));
        json_object_set_new(r, "watch", json_string(watchDir.c_str()));
        json_object_set_new(r, "autoPlay", json_boolean(autoPlay));
        json_object_set_new(r, "clkInPpq", json_integer(clkInPpq));
        json_object_set_new(r, "clkOutPpq", json_integer(clkOutPpq));
        json_object_set_new(r, "bpmKnob", json_real(params[BPM_PARAM].getValue()));
        json_object_set_new(r, "mute", json_integer((json_int_t) link->muteMask.load()));
        json_object_set_new(r, "loopBeatStart", json_integer(link->loopStart.load()));
        json_object_set_new(r, "loopBeatLen", json_integer(link->loopLen.load()));
        return r;
    }
    void dataFromJson(json_t* r) override {
        if (!r) return;
        json_t* a = json_object_get(r, "autoPlay");
        json_t* w = json_object_get(r, "watch");
        json_t* f = json_object_get(r, "file");
        json_t* fa = json_object_get(r, "files");
        std::vector<std::pair<std::string, int>> files;
        {
            std::lock_guard<std::mutex> g(mu);
            (void) a;
            if (w && json_is_string(w)) watchDir = json_string_value(w);
            if (fa && json_is_array(fa)) {
                size_t i; json_t* v;
                json_array_foreach(fa, i, v) {
                    if (json_is_object(v)) {
                        json_t* pth = json_object_get(v, "path"); json_t* st = json_object_get(v, "start");
                        if (pth && json_is_string(pth)) files.push_back({json_string_value(pth), st ? (int) json_integer_value(st) : 0});
                    } else if (json_is_string(v)) files.push_back({json_string_value(v), (int) files.size()});
                }
            } else if (f && json_is_string(f) && json_string_length(f) > 0) files.push_back({json_string_value(f), 0});
        }
        json_t* jci = json_object_get(r, "clkInPpq"); json_t* jco = json_object_get(r, "clkOutPpq"); json_t* jbk = json_object_get(r, "bpmKnob");
        if (jci && json_is_integer(jci)) clkInPpq = (int) clamp((float) json_integer_value(jci), 1.f, 48.f);
        if (jco && json_is_integer(jco)) clkOutPpq = (int) clamp((float) json_integer_value(jco), 1.f, 48.f);
        if (jbk && json_is_number(jbk)) { bpmRestore = (float) json_number_value(jbk); bpmRestoreUntil = system::getTime() + 4.0; }
        json_t* jm = json_object_get(r, "mute");
        if (jm && json_is_integer(jm)) link->muteMask = (uint32_t) json_integer_value(jm);
        json_t* jls = json_object_get(r, "loopBeatStart"); json_t* jll = json_object_get(r, "loopBeatLen");
        if (!files.empty()) {
            bool ap; { std::lock_guard<std::mutex> g(mu); ap = autoPlay; autoPlay = false; }
            for (size_t i = 0; i < files.size(); i++) loadFile(files[i].first, files[i].second, i == 0);
            { std::lock_guard<std::mutex> g(mu); autoPlay = ap; }
        }
        json_t* jsc = json_object_get(r, "script");
        if (jsc && json_is_string(jsc)) {
            std::lock_guard<std::mutex> g(sbox->m);
            sbox->code = json_string_value(jsc);
            sbox->status = "READY"; sbox->state = 0; sbox->detail = "press RUN SCRIPT to run it again";
        }
        json_t* jsv = json_object_get(r, "scriptView");
        if (jsv) scriptView = json_boolean_value(jsv);
        json_t* jsp = json_object_get(r, "spreadScript");
        if (jsp) spreadScript = json_boolean_value(jsp);
        json_t* jsm = json_object_get(r, "scriptMidi");
        if (files.empty() && jsm && json_is_string(jsm)) {
            std::vector<uint8_t> d = string::fromBase64(json_string_value(jsm));
            json_t* jsn = json_object_get(r, "scriptMidiName");
            std::string nm = jsn && json_is_string(jsn) ? json_string_value(jsn) : "script.mid";
            bool ap; { std::lock_guard<std::mutex> g(mu); ap = autoPlay; autoPlay = false; }
            loadBytes(d, nm);
            { std::lock_guard<std::mutex> g(mu); autoPlay = ap; }
        }
        if (jls && json_is_integer(jls)) link->loopStart = (int) json_integer_value(jls);
        if (jll && json_is_integer(jll)) link->loopLen = (int) json_integer_value(jll);
    }
};

static void playerLoadDialog(SynTHBloKPlayer* m, int startLane = 0, bool replaceAll = true) {
    std::string d;
    { std::lock_guard<std::mutex> g(m->mu); d = m->filePath.empty() ? "" : system::getDirectory(m->filePath); }
    osdialog_filters* fl = osdialog_filters_parse("MIDI:mid,midi");
    char* p = osdialog_file(OSDIALOG_OPEN, d.empty() ? nullptr : d.c_str(), nullptr, fl);
    osdialog_filters_free(fl);
    if (p) { m->loadFile(p, startLane, replaceAll); std::free(p); }
}
static bool playerFolderDialog(SynTHBloKPlayer* m) {
    std::string d;
    { std::lock_guard<std::mutex> g(m->mu); d = m->watchDir; }
    char* p = osdialog_file(OSDIALOG_OPEN_DIR, d.empty() ? nullptr : d.c_str(), nullptr, nullptr);
    if (!p) return false;
    { std::lock_guard<std::mutex> g(m->mu); m->watchDir = p; }
    std::free(p);
    return true;
}

static std::string playerCleanScript(std::string code) {
    std::string out, line;
    size_t i = 0;
    while (i <= code.size()) {
        size_t e = code.find('\n', i);
        if (e == std::string::npos) e = code.size();
        line = code.substr(i, e - i);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t k = line.find_first_not_of(" \t");
        if (!(k != std::string::npos && line.compare(k, 3, "```") == 0)) { out += line; out += "\n"; }
        i = e + 1;
    }
    for (char& c : out) if (c == '\t') c = ' ';
    return out;
}

static void playerPasteScript(SynTHBloKPlayer* m) {
    const char* clip = glfwGetClipboardString(APP->window->win);
    std::string code = clip ? clip : "";
    auto sb = m->sbox;
    std::lock_guard<std::mutex> g(sb->m);
    if (sb->busy) return;
    if (code.find_first_not_of(" \t\r\n") == std::string::npos) { sb->status = "CLIPBOARD EMPTY"; sb->state = 3; sb->detail = "copy a script first"; return; }
    if (code.size() > (1u << 20)) { sb->status = "TOO BIG"; sb->state = 3; sb->detail = "scripts can be up to 1 MB"; return; }
    sb->code = playerCleanScript(code);
    sb->status = "PASTED"; sb->state = 1; sb->detail = "press RUN SCRIPT";
    m->scriptView = true;
    m->scriptScroll = 0;
}

static void playerRunScript(SynTHBloKPlayer* m) {
    auto sb = m->sbox;
    std::string code;
    {
        std::lock_guard<std::mutex> g(sb->m);
        if (sb->busy) return;
        if (sb->code.empty()) { sb->status = "NO SCRIPT"; sb->state = 3; sb->detail = "press PASTE SCRIPT first"; return; }
        code = sb->code;
        sb->busy = true; sb->ready = false; sb->status = "RUNNING"; sb->state = 1; sb->detail = "safe box: notes only";
    }
    m->scriptView = true;
    std::thread([sb, code]() {
        struct Got { std::vector<std::pair<std::string, std::vector<uint8_t>>> files; };
        Got got;
        nzt_py_sink sink;
        sink.user = &got;
        sink.midi = [](void* u, const char* name, const uint8_t* d, size_t n) {
            static_cast<Got*>(u)->files.push_back({name ? name : "script.mid", std::vector<uint8_t>(d, d + n)});
        };
        auto done = std::make_shared<std::atomic<bool>>(false);
        std::thread([done]() {
            for (int i = 0; i < 500 && !done->load(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (!done->load()) nzt_py_stop();
        }).detach();
        char msg[256], out[256];
        auto t0 = std::chrono::steady_clock::now();
        int rc = nzt_py_run(code.data(), code.size(), 64u << 20, &sink, msg, sizeof msg, out, sizeof out);
        done->store(true);
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        int pick = -1, best = -1;
        for (int i = 0; i < (int) got.files.size(); i++) {
            std::string up = string::uppercase(got.files[i].first);
            int sc = up.find("FULL_ARRANGEMENT") != std::string::npos ? 2 : (up.find("ARRANGEMENT") != std::string::npos ? 1 : 0);
            if (sc >= best) { best = sc; pick = i; }
        }
        std::lock_guard<std::mutex> g(sb->m);
        sb->busy = false;
        char buf[160];
        if (rc == NZT_PY_OK && pick >= 0) {
            MidiSong s;
            std::string err;
            const auto& f = got.files[pick].second;
            if (synthblok::parseMidi(f.data(), f.size(), s, err)) {
                int notes = 0;
                for (const auto& e : s.ev) if (e.on) notes++;
                snprintf(buf, sizeof buf, "RAN OK %.1fs", secs);
                sb->status = buf; sb->state = 2;
                snprintf(buf, sizeof buf, "%d trk  %d notes  no files/net", s.lanes, notes);
                sb->detail = buf;
                sb->midi = f; sb->midiName = got.files[pick].first; sb->ready = true;
            } else {
                sb->status = "BAD MIDI"; sb->state = 3; sb->detail = err;
            }
        } else if (rc == NZT_PY_OK) {
            sb->status = "NO NOTES"; sb->state = 3;
            std::string o = out;
            while (!o.empty() && (o.back() == '\n' || o.back() == ' ')) o.pop_back();
            size_t nl = o.rfind('\n');
            sb->detail = o.empty() ? "the script made no MIDI" : "printed: " + (nl == std::string::npos ? o : o.substr(nl + 1));
            if (code.find("MOZART") != std::string::npos && code.find("def compose") == std::string::npos) sb->detail = "that is the COMPACT prompt: paste FULL CODEX";
        } else {
            sb->status = rc == NZT_PY_TIMEOUT ? "STOPPED: TOO LONG" : rc == NZT_PY_NOMEM ? "STOPPED: MEMORY" : rc == NZT_PY_TOOBIG ? "STOPPED: TOO BIG" : rc == NZT_PY_BUSY ? "BUSY" : "SCRIPT ERROR";
            sb->state = 3;
            sb->detail = msg;
        }
    }).detach();
}

#undef nvgFillColor
#undef nvgStrokeColor
#include "MixLook.hpp"
namespace {
const NVGcolor PP_AMB = nvgRGB(0xff, 0xc8, 0x64);
const NVGcolor PP_DISP = nvgRGB(0x08, 0x08, 0x08);
const NVGcolor PP_TXT = nvgRGB(0xe6, 0xe6, 0xe6);
const NVGcolor PP_DIM = nvgRGB(0xe6, 0xe6, 0xe6);
const NVGcolor PP_OFF = nvgRGB(0x2c, 0x2c, 0x2e);
const NVGcolor PP_IDLE = nvgRGB(0x2a, 0x2a, 0x2d);

struct PPAmberLed : GrayModuleLightWidget {
    PPAmberLed() { addBaseColor(nvgRGB(0xff, 0xc8, 0x64)); }
    void step() override {
        MultiLightWidget::step();
        float b = 0.f;
        if (module) for (int i = 0; i < 3; i++) b = std::max(b, module->lights[firstLightId + i].getBrightness());
        setBrightnesses({b});
    }
};

struct PPKnob : NztGK_T {
    void drawLayer(const DrawArgs& args, int layer) override {
        NztGK_T::drawLayer(args, layer);
        if (layer != 1) return;
        engine::ParamQuantity* pq = getParamQuantity();
        float v = pq ? clamp(pq->getScaledValue(), 0.f, 1.f) : 0.5f;
        float cx = 0.5f * box.size.x, cy = 0.5f * box.size.y, r = mm2px(3.6f);
        float a0 = (float) M_PI * 0.75f, a1 = (float) M_PI * 2.25f;
        nvgLineCap(args.vg, NVG_ROUND);
        nvgStrokeWidth(args.vg, mm2px(0.5f));
        nvgBeginPath(args.vg);
        nvgArc(args.vg, cx, cy, r, a0, a1, NVG_CW);
        nvgStrokeColor(args.vg, nvgRGBA(0xb4, 0xb4, 0xb4, 40));
        nvgStroke(args.vg);
        if (v > 0.001f) {
            nvgBeginPath(args.vg);
            nvgArc(args.vg, cx, cy, r, a0, a0 + (a1 - a0) * v, NVG_CW);
            nvgStrokeColor(args.vg, PP_AMB);
            nvgStroke(args.vg);
        }
    }
};

struct PPTitle : TransparentWidget {
    const char* name = "";
    const char* desc = "";
    void draw(const DrawArgs& args) override {
        nztHeaderTitle(args.vg, this, name, desc);
    }
    static PPTitle* create(const char* name, const char* desc) {
        PPTitle* t = createWidget<PPTitle>(mm2px(Vec(11.5f, 0.f)));
        t->box.size = mm2px(Vec(130.f, 7.f));
        t->name = name; t->desc = desc;
        return t;
    }
};
}

struct PlayerDisplay : TransparentWidget {
    SynTHBloKPlayer* module = nullptr;
    std::shared_ptr<window::Font> font;
    int hoverLane = -1;
    static constexpr float kRowH = 8.0f, kY0 = 47.f;

    int laneAt(Vec p) const {
        float colW = (box.size.x - 8) / 2.f;
        if (p.y < kY0 || p.y >= kY0 + 8 * kRowH || p.x < 4 || p.x >= 4 + 2 * colW) return -1;
        int col = (int) ((p.x - 4) / colW), row = (int) ((p.y - kY0) / kRowH);
        return col * 8 + row;
    }

    void draw(const DrawArgs& a) override {
        nvgBeginPath(a.vg);
        nvgRoundedRect(a.vg, 0, 0, box.size.x, box.size.y, 2.f);
        nvgFillColor(a.vg, PP_DISP);
        nvgFill(a.vg);
    }
    void drawLayer(const DrawArgs& a, int layer) override {
        if (layer != 1) return;
        if (!font) font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
        if (!font) return;
        nvgFontFaceId(a.vg, font->handle);
        nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        bool sv = module && module->scriptView.load();
        drawTabs(a, sv);
        if (sv) { drawScript(a); return; }
        nvgFontFaceId(a.vg, font->handle);
        nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);

        std::string l1 = "NO FILE", l2 = "CLICK HERE OR LOAD";
        std::vector<std::string> names;
        float pos = 0.f, lpos = 0.f, el = 0.f; int bn = 0, bt = 0; uint32_t mask = 0, smask = 0xFFFF, muteM = 0; int lanes = 0;
        if (module) {
            std::lock_guard<std::mutex> g(module->mu);
            if (!module->filePath.empty()) l1 = module->fileLabel.empty() ? baseName(module->filePath) : module->fileLabel;
            lanes = module->lanesUi; names = module->laneNamesUi;
            char buf[96];
            if (lanes > 0) { snprintf(buf, sizeof buf, "%d TRK  %.0f BPM  %.0fs", lanes, module->bpmUi, module->lengthUi); l2 = buf; }
            else l2 = module->status;
            if (!module->notice.empty() && system::getTime() < module->noticeUntil) l2 = module->notice;
            pos = module->playPos; mask = module->activeMask;
            smask = module->slotMask.load(); muteM = module->link->muteMask.load();
            lpos = module->loopPos; el = module->elapsedUi; bn = module->barNow; bt = module->barsTotal;
        } else {
            l1 = "acid_bedrock_export.mid"; l2 = "8 TRK  140 BPM  27s"; lanes = 8; pos = 0.4f; lpos = 0.62f; el = 10.8f; bn = 7; bt = 16; mask = 0x15;
            names = {"Kick", "Snare", "Hats", "Bass", "Acid", "Pad", "Lead", "FX"};
        }
        if (l1.size() > 17) l1 = l1.substr(0, 15) + "..";
        if (l2.size() > 30) l2 = l2.substr(0, 27) + "...";

        NVGcolor amber = PP_TXT, dim = PP_DIM;
        nvgFontSize(a.vg, 10.f); nvgFillColor(a.vg, amber); nvgText(a.vg, 4, 4, l1.c_str(), nullptr);
        nvgFontSize(a.vg, 8.f);  nvgFillColor(a.vg, dim);   nvgText(a.vg, 4, 17, l2.c_str(), nullptr);

        {
            float lx = 4, lw = 24.f, tw = 40.f;
            float bx = lx + lw, bw = box.size.x - 4 - tw - bx, bh = 3.5f;
            char t1[24], t2[24];
            snprintf(t1, sizeof t1, "%d:%02d", (int) el / 60, (int) el % 60);
            if (bt > 0) snprintf(t2, sizeof t2, "BAR %d/%d", bn, bt); else snprintf(t2, sizeof t2, "BAR -");
            float ys[2] = {28.5f, 36.5f};
            float vs[2] = {pos, lpos};
            const char* nm[2] = {"TRACK", "LOOP"};
            const std::string rt[2] = {t1, t2};
            nvgFontSize(a.vg, 7.f);
            for (int i = 0; i < 2; i++) {
                nvgFillColor(a.vg, dim); nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
                nvgText(a.vg, lx, ys[i] - 1.8f, nm[i], nullptr);
                nvgBeginPath(a.vg); nvgRoundedRect(a.vg, bx, ys[i], bw, bh, 1.5f); nvgFillColor(a.vg, PP_OFF); nvgFill(a.vg);
                nvgBeginPath(a.vg); nvgRoundedRect(a.vg, bx, ys[i], std::max(0.f, bw * clamp(vs[i], 0.f, 1.f)), bh, 1.5f);
                nvgFillColor(a.vg, PP_AMB); nvgFill(a.vg);
                if (i == 1) {
                    nvgStrokeWidth(a.vg, 0.8f); nvgStrokeColor(a.vg, PP_DISP);
                    for (int k = 1; k < 4; k++) { nvgBeginPath(a.vg); nvgMoveTo(a.vg, bx + bw * k / 4.f, ys[i]); nvgLineTo(a.vg, bx + bw * k / 4.f, ys[i] + bh); nvgStroke(a.vg); }
                }
                nvgFillColor(a.vg, dim); nvgTextAlign(a.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
                nvgText(a.vg, box.size.x - 4, ys[i] - 1.8f, rt[i].c_str(), nullptr);
            }
            nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        }

        float colW = (box.size.x - 8) / 2.f, rowH = kRowH, y0 = kY0;
        nvgFontSize(a.vg, 7.5f);
        for (int l = 0; l < 16; l++) {
            int col = l / 8, row = l % 8;
            float x = 4 + col * colW, y = y0 + row * rowH;
            bool used = l < lanes && ((smask >> l) & 1), on = (mask >> l) & 1;
            nvgBeginPath(a.vg); nvgRoundedRect(a.vg, x, y + 1.5f, 5.f, 5.f, 1.f);
            bool mu = used && ((muteM >> l) & 1u);
            nvgFillColor(a.vg, mu ? nvgRGB(0x3a, 0x3a, 0x3d) : on ? PP_AMB : used ? nvgRGB(0x5c, 0x5c, 0x60) : PP_OFF);
            nvgFill(a.vg);
            if (l == hoverLane) {
                nvgBeginPath(a.vg); nvgRoundedRect(a.vg, x - 2.f, y + 0.5f, colW - 1.f, rowH - 1.f, 1.5f);
                nvgStrokeWidth(a.vg, 0.8f); nvgStrokeColor(a.vg, nvgRGBA(0xff, 0xc8, 0x64, 200)); nvgStroke(a.vg);
            }
            if (!used) {
                char em[24]; snprintf(em, sizeof em, "%02d %s", l + 1, l == hoverLane ? "CLICK TO LOAD" : "---");
                nvgFillColor(a.vg, l == hoverLane ? dim : nvgRGB(0x6e, 0x6e, 0x72));
                nvgText(a.vg, x + 8, y + 0.5f, em, nullptr);
            }
            if (used) {
                std::string nm = (l < (int) names.size()) ? names[l] : "";
                char num[8]; snprintf(num, sizeof num, "%02d ", l + 1);
                std::string t = std::string(num) + nm;
                if (t.size() > 14) t = t.substr(0, 13) + ".";
                nvgFillColor(a.vg, mu ? nvgRGB(0x6e, 0x6e, 0x72) : on ? amber : dim);
                nvgText(a.vg, x + 8, y + 0.5f, t.c_str(), nullptr);
            }
        }
    }
    float tabMidiX = 0.f, tabScriptX = 0.f;
    void drawTabs(const DrawArgs& a, bool sv) {
        nvgFontSize(a.vg, 7.f);
        float bnd[4];
        float wS = nvgTextBounds(a.vg, 0, 0, "SCRIPT", nullptr, bnd);
        float wM = nvgTextBounds(a.vg, 0, 0, "MIDI", nullptr, bnd);
        tabScriptX = box.size.x - 4.f - wS;
        tabMidiX = tabScriptX - 5.f - wM;
        nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgFillColor(a.vg, sv ? PP_DIM : PP_AMB);
        nvgText(a.vg, tabMidiX, 5.f, "MIDI", nullptr);
        nvgFillColor(a.vg, sv ? PP_AMB : PP_DIM);
        nvgText(a.vg, tabScriptX, 5.f, "SCRIPT", nullptr);
        float ux = sv ? tabScriptX : tabMidiX, uw = sv ? wS : wM;
        nvgBeginPath(a.vg); nvgRect(a.vg, ux, 13.f, uw, 0.8f); nvgFillColor(a.vg, PP_AMB); nvgFill(a.vg);
    }
    int visibleLines() const { return std::max(1, (int) ((box.size.y - 26.f - 17.f) / 7.6f)); }
    void drawScript(const DrawArgs& a) {
        std::string code, name, status, detail;
        int state = 0;
        {
            std::lock_guard<std::mutex> g(module->sbox->m);
            code = module->sbox->code; name = module->sbox->name; status = module->sbox->status; detail = module->sbox->detail; state = module->sbox->state;
        }
        std::vector<std::string> lines;
        size_t i = 0;
        while (i < code.size()) {
            size_t e = code.find('\n', i);
            if (e == std::string::npos) e = code.size();
            lines.push_back(code.substr(i, e - i));
            i = e + 1;
        }
        while (!lines.empty() && lines.back().find_first_not_of(' ') == std::string::npos) lines.pop_back();
        const NVGcolor green = nvgRGB(0x6e, 0xd2, 0x78), red = nvgRGB(0xff, 0x6e, 0x55);
        nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgFontSize(a.vg, 8.f); nvgFillColor(a.vg, PP_AMB);
        nvgText(a.vg, 4, 4.5f, "SAFE BOX", nullptr);
        nvgFontSize(a.vg, 6.6f);
        float bnd[4];
        float cw = std::max(1.f, nvgTextBounds(a.vg, 0, 0, "MMMMMMMMMM", nullptr, bnd) / 10.f);
        int vis = visibleLines();
        int maxScroll = std::max(0, (int) lines.size() - vis);
        int sc = clamp(module->scriptScroll.load(), 0, maxScroll);
        if (sc != module->scriptScroll.load()) module->scriptScroll = sc;
        float x0 = 4.f, xc = 17.f, y = 17.f;
        int maxc = std::max(4, (int) ((box.size.x - xc - 3.f) / cw));
        if (lines.empty()) {
            nvgFillColor(a.vg, PP_DIM);
            nvgText(a.vg, x0, y, "Copy a Python script, then press", nullptr);
            nvgText(a.vg, x0, y + 7.6f, "PASTE SCRIPT and RUN SCRIPT.", nullptr);
            nvgText(a.vg, x0, y + 22.8f, "Runs in a locked box: it can only", nullptr);
            nvgText(a.vg, x0, y + 30.4f, "make notes. No files, no internet,", nullptr);
            nvgText(a.vg, x0, y + 38.f, "no programs, no installs.", nullptr);
            nvgText(a.vg, x0, y + 53.2f, "Works with mido, MIDIUtil,", nullptr);
            nvgText(a.vg, x0, y + 60.8f, "pretty_midi and nzt.", nullptr);
        }
        for (int k = 0; k < vis && sc + k < (int) lines.size(); k++) {
            char num[8]; snprintf(num, sizeof num, "%3d", sc + k + 1);
            nvgFillColor(a.vg, nvgRGB(0x55, 0x55, 0x5a));
            nvgText(a.vg, x0 - 2.f, y + k * 7.6f, num, nullptr);
            std::string t = lines[sc + k];
            if ((int) t.size() > maxc) t = t.substr(0, maxc - 1) + "~";
            nvgFillColor(a.vg, PP_TXT);
            nvgText(a.vg, xc, y + k * 7.6f, t.c_str(), nullptr);
        }
        if (maxScroll > 0) {
            float th = box.size.y - 26.f - 17.f, bh = std::max(6.f, th * vis / (float) lines.size());
            float by = 17.f + (th - bh) * sc / (float) maxScroll;
            nvgBeginPath(a.vg); nvgRoundedRect(a.vg, box.size.x - 2.5f, by, 1.5f, bh, 0.75f); nvgFillColor(a.vg, PP_OFF); nvgFill(a.vg);
        }
        float ys = box.size.y - 24.5f;
        nvgBeginPath(a.vg); nvgRect(a.vg, 4.f, ys, box.size.x - 8.f, 0.6f); nvgFillColor(a.vg, PP_OFF); nvgFill(a.vg);
        nvgFontSize(a.vg, 7.f);
        NVGcolor sc2 = state == 2 ? green : state == 3 ? red : PP_AMB;
        float sw = nvgTextBounds(a.vg, 0, 0, status.c_str(), nullptr, bnd);
        nvgFillColor(a.vg, sc2);
        nvgTextAlign(a.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
        nvgText(a.vg, box.size.x - 4.f, ys + 3.f, status.c_str(), nullptr);
        nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        int nmax = std::max(3, (int) ((box.size.x - 12.f - sw) / std::max(1.f, cw * 7.f / 6.6f)));
        if ((int) name.size() > nmax) name = name.substr(0, nmax - 1) + "~";
        nvgFillColor(a.vg, PP_TXT);
        nvgText(a.vg, 4.f, ys + 3.f, name.c_str(), nullptr);
        nvgFontSize(a.vg, 6.2f);
        int dmax = std::max(4, (int) ((box.size.x - 8.f) / std::max(1.f, cw * 6.2f / 6.6f)));
        if ((int) detail.size() > dmax) detail = detail.substr(0, dmax - 1) + "~";
        nvgFillColor(a.vg, state == 3 ? red : PP_DIM);
        nvgText(a.vg, 4.f, ys + 12.5f, detail.c_str(), nullptr);
    }
    void onHoverScroll(const event::HoverScroll& e) override {
        if (!module || !module->scriptView.load()) return;
        int d = e.scrollDelta.y > 0 ? -3 : e.scrollDelta.y < 0 ? 3 : 0;
        module->scriptScroll = std::max(0, module->scriptScroll.load() + d);
        e.consume(this);
    }
    void onButton(const event::Button& e) override {
        if (!module || e.action != GLFW_PRESS) return;
        if (e.button == GLFW_MOUSE_BUTTON_LEFT && e.pos.y < 14.f && e.pos.x >= tabMidiX - 2.f) {
            module->scriptView = e.pos.x >= tabScriptX - 2.f;
            e.consume(this);
            return;
        }
        if (module->scriptView.load()) { e.consume(this); return; }
        int lane = laneAt(e.pos);
        if (e.button == GLFW_MOUSE_BUTTON_LEFT) {
            if (lane >= 0) playerLoadDialog(module, lane, false);
            else playerLoadDialog(module);
            e.consume(this);
        } else if (e.button == GLFW_MOUSE_BUTTON_RIGHT && lane >= 0) {
            module->removeSlot(lane);
            e.consume(this);
        }
    }
    void onHover(const event::Hover& e) override { hoverLane = (module && module->scriptView.load()) ? -1 : laneAt(e.pos); e.consume(this); }
    void onLeave(const event::Leave& e) override { hoverLane = -1; }
};

struct PlayerButton : TransparentWidget {
    mixlook::FsKey soft;
    std::string label;
    std::function<std::string()> dyn;
    float fs = 9.5f;
    bool hover = false;
    std::function<void()> onClick;
    std::function<bool()> lit;
    std::shared_ptr<window::Font> font;
    bool hasLamp = false;
    NVGcolor lampCol = nvgRGB(0xff, 0xc8, 0x64);

    void drawLayer(const DrawArgs& a, int layer) override {
        if (layer != 1) return;
        if (!font) font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
        bool on = lit && lit();
        soft.run(this, on ? 1.f : 0.f);
        nvgSave(a.vg);
        nvgTranslate(a.vg, 0.5f, 0.5f);
        soft.paint(a.vg, Vec(box.size.x - 1.f, box.size.y - 1.f), mixlook::FsKey::off(mixlook::kFsGrey), PP_AMB);
        nvgRestore(a.vg);
        float tx = box.size.x / 2;
        if (hasLamp) {
            float ls = mm2px(1.5f);
            nvgBeginPath(a.vg);
            nvgRoundedRect(a.vg, mm2px(2.2f), (box.size.y - ls) / 2 + soft.dip(), ls, ls, 0.6f);
            nvgFillColor(a.vg, on ? nvgRGB(0x10, 0x10, 0x10) : lampCol);
            nvgFill(a.vg);
            tx += mm2px(1.4f);
        }
        if (!font) return;
        nvgFontFaceId(a.vg, font->handle);
        nvgFontSize(a.vg, fs);
        nvgFillColor(a.vg, on ? nvgRGB(0x10, 0x10, 0x10) : nvgRGB(0xd6, 0xd6, 0xd6));
        nvgTextAlign(a.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        std::string t = dyn ? dyn() : label;
        nvgText(a.vg, tx, box.size.y / 2 + 0.5f + soft.dip(), t.c_str(), nullptr);
    }
    void onButton(const event::Button& e) override {
        if (e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT) {
            if (onClick) onClick();
            e.consume(this);
        }
    }
    void onHover(const event::Hover& e) override { e.consume(this); }
    void onEnter(const event::Enter& e) override { hover = true; }
    void onLeave(const event::Leave& e) override { hover = false; }
};

struct PPCard : TransparentWidget {
    Module* module = nullptr;
    void draw(const DrawArgs& a) override {
        LightFlag* lf = module ? dynamic_cast<LightFlag*>(module) : nullptr;
        if (lf && lf->lightPanel) return;
        nvgBeginPath(a.vg);
        nvgRoundedRect(a.vg, 0, 0, box.size.x, box.size.y, 2.f);
        nvgFillColor(a.vg, nvgRGB(0x1b, 0x1b, 0x1b));
        nvgFill(a.vg);
    }
};

struct BpmDisplay : TransparentWidget {
    SynTHBloKPlayer* module = nullptr;
    std::shared_ptr<window::Font> font;
    void drawLayer(const DrawArgs& a, int layer) override {
        if (layer != 1) return;
        if (!font) font = APP->window->loadFont(asset::system("res/fonts/ShareTechMono-Regular.ttf"));
        float W = box.size.x, H = box.size.y;
        nvgBeginPath(a.vg); nvgRoundedRect(a.vg, 0, 0, W, H, 2.f); nvgFillColor(a.vg, PP_DISP); nvgFill(a.vg);
        if (!font) return;
        float bpm = module ? module->bpmNow.load() : 161.f;
        bool ext = module ? module->extClk.load() : false;
        char b[16];
        if (bpm >= 100.f) snprintf(b, sizeof b, "%.1f", bpm); else snprintf(b, sizeof b, "%.2f", bpm);
        nvgFontFaceId(a.vg, font->handle);
        nvgFontSize(a.vg, 7.5f); nvgFillColor(a.vg, ext ? PP_AMB : PP_TXT);
        nvgTextAlign(a.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgText(a.vg, 2.f, H * 0.5f + 0.5f, b, nullptr);
        nvgFontSize(a.vg, 4.6f); nvgFillColor(a.vg, ext ? PP_AMB : PP_DIM);
        nvgTextAlign(a.vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgText(a.vg, W - 1.8f, H * 0.5f + 0.5f, ext ? "EXT" : "BPM", nullptr);
    }
};
struct KnobDimOverlay : TransparentWidget {
    SynTHBloKPlayer* module = nullptr;
    void drawLayer(const DrawArgs& a, int layer) override {
        if (layer != 1 || !module || !module->extClk.load()) return;
        nvgBeginPath(a.vg); nvgCircle(a.vg, box.size.x * 0.5f, box.size.y * 0.5f, box.size.x * 0.5f);
        nvgFillColor(a.vg, nvgRGBA(10, 10, 10, 170)); nvgFill(a.vg);
    }
};

struct SynTHBloKPlayerWidget : ModuleWidget {
    int tick = 0;

    SynTHBloKPlayerWidget(SynTHBloKPlayer* module) {
        setModule(module);
        setPanel(APP->window->loadSvg(asset::plugin(pluginInstance, "res/SynTHBloKPlayer.svg")));
        using namespace rack::componentlibrary;

        addStdScrews(this);
        addNztFooter(this);
        addLightSwap(this, "res/SynTHBloKPlayer.svg");
        addChild(PPTitle::create("PLAYER PLUS", "MIDI FILE PLAYER"));

        auto* disp = new PlayerDisplay();
        disp->module = module;
        disp->box.pos = mm2px(Vec(4.f, 10.f));
        disp->box.size = mm2px(Vec(52.96f, 42.f));
        mixlook::fsAddScreen(this, disp);

        auto* bl = new PlayerButton();
        bl->label = "LOAD"; bl->fs = 8.f;
        bl->box.pos = mm2px(Vec(4.f, 55.f)); bl->box.size = mm2px(Vec(12.f, 5.2f));
        bl->onClick = [=]() { if (module) playerLoadDialog(module); };
        addChild(bl);

        auto* bc = new PlayerButton();
        bc->label = "CLEAR"; bc->fs = 8.f;
        bc->box.pos = mm2px(Vec(44.96f, 55.f)); bc->box.size = mm2px(Vec(12.f, 5.2f));
        bc->onClick = [=]() { if (module) module->clearFile(); };
        addChild(bc);

        auto* bw = new PlayerButton();
        bw->label = "WATCH"; bw->fs = 8.f;
        bw->box.pos = mm2px(Vec(17.f, 55.f)); bw->box.size = mm2px(Vec(12.f, 5.2f));
        bw->onClick = [=]() {
            if (!module) return;
            bool watching; { std::lock_guard<std::mutex> g(module->mu); watching = !module->watchDir.empty(); }
            if (watching) { std::lock_guard<std::mutex> g(module->mu); module->watchDir.clear(); }
            else if (playerFolderDialog(module)) primed = false;
        };
        bw->lit = [=]() { if (!module) return false; std::lock_guard<std::mutex> g(module->mu); return !module->watchDir.empty(); };
        addChild(bw);

        auto* bp = new PlayerButton();
        bp->fs = 6.5f;
        bp->box.pos = mm2px(Vec(30.f, 55.f)); bp->box.size = mm2px(Vec(13.96f, 5.2f));
        bp->label = "OPEN MIDI";
        bp->onClick = [=]() { if (module) playerLoadDialog(module); };
        addChild(bp);

        {
            auto* card = new PPCard();
            card->module = module;
            card->box.pos = mm2px(Vec(2.f, 65.f)); card->box.size = mm2px(Vec(56.96f, 8.2f));
            addChild(card);
            auto* bs = new PlayerButton();
            bs->label = "PASTE SCRIPT"; bs->fs = 7.f;
            bs->box.pos = mm2px(Vec(4.f, 66.5f)); bs->box.size = mm2px(Vec(25.98f, 5.2f));
            bs->onClick = [=]() { if (module) playerPasteScript(module); };
            bs->hasLamp = true;
            addChild(bs);
            auto* br = new PlayerButton();
            br->label = "RUN SCRIPT"; br->fs = 7.f;
            br->box.pos = mm2px(Vec(30.98f, 66.5f)); br->box.size = mm2px(Vec(25.98f, 5.2f));
            br->onClick = [=]() { if (module) playerRunScript(module); };
            br->hasLamp = true; br->lampCol = nvgRGB(0x6e, 0xd2, 0x78);
            br->lit = [=]() { if (!module) return false; std::lock_guard<std::mutex> g(module->sbox->m); return module->sbox->busy; };
            addChild(br);
        }

        float y1 = 90.7f;
        {
            addChild(createLightCentered<SmallLight<FireYellowLight>>(mm2px(Vec(8.f, y1)), module, SynTHBloKPlayer::RUN_LIGHT));
            auto* run = createParamCentered<TL1105>(mm2px(Vec(8.f, y1)), module, SynTHBloKPlayer::RUN_PARAM);
            run->momentary = false; addParam(run);
            addChild(createLightCentered<SmallLight<FireRedLight>>(mm2px(Vec(19.f, y1)), module, SynTHBloKPlayer::RESET_LIGHT));
            addParam(createParamCentered<TL1105>(mm2px(Vec(19.f, y1)), module, SynTHBloKPlayer::RESET_PARAM));
            addChild(createLightCentered<SmallLight<FireDeepLight>>(mm2px(Vec(30.f, y1)), module, SynTHBloKPlayer::LOOP_LIGHT));
            auto* lp = createParamCentered<TL1105>(mm2px(Vec(30.f, y1)), module, SynTHBloKPlayer::LOOP_PARAM);
            lp->momentary = false; addParam(lp);
        }
        addParam(createParamCentered<PPKnob>(mm2px(Vec(43.f, y1)), module, SynTHBloKPlayer::BPM_PARAM));
        {
            auto* dim = new KnobDimOverlay(); dim->module = module;
            dim->box.size = mm2px(Vec(7.2f, 7.2f)); dim->box.pos = mm2px(Vec(43.f, y1)).minus(dim->box.size.div(2.f));
            addChild(dim);
            auto* bd = new BpmDisplay(); bd->module = module;
            bd->box.size = mm2px(Vec(10.6f, 3.1f)); bd->box.pos = mm2px(Vec(43.f, 97.3f)).minus(bd->box.size.div(2.f));
            mixlook::fsAddScreen(this, bd);
        }
        addParam(createParamCentered<PPKnob>(mm2px(Vec(54.5f, y1)), module, SynTHBloKPlayer::TRANSPOSE_PARAM));

        float y2 = 115.2f;
        addInput(createInputCentered<BlackJack>(mm2px(Vec(7.5f, y2)), module, SynTHBloKPlayer::RUN_INPUT));
        addInput(createInputCentered<BlackJack>(mm2px(Vec(16.5f, y2)), module, SynTHBloKPlayer::RESET_INPUT));
        addInput(createInputCentered<BlackJack>(mm2px(Vec(25.5f, y2)), module, SynTHBloKPlayer::SPEED_INPUT));
        addOutput(createOutputCentered<BlackJack>(mm2px(Vec(36.5f, y2)), module, SynTHBloKPlayer::CLOCK_OUTPUT));
        addOutput(createOutputCentered<BlackJack>(mm2px(Vec(45.5f, y2)), module, SynTHBloKPlayer::RESET_OUTPUT));
        addOutput(createOutputCentered<BlackJack>(mm2px(Vec(54.5f, y2)), module, SynTHBloKPlayer::EOC_OUTPUT));

        auto led = [&](int idx, float x, float y) {
            addChild(createLightCentered<TinyLight<PPAmberLed>>(mm2px(Vec(x, y)), module, SynTHBloKPlayer::LED_LIGHT + idx * 3));
        };
        led(0, 7.5f, y2 - 6.2f); led(1, 16.5f, y2 - 6.2f); led(56, 25.5f, y2 - 6.2f);
        led(2, 36.5f, y2 - 6.2f); led(3, 45.5f, y2 - 6.2f); led(4, 54.5f, y2 - 6.2f);

        for (int l = 0; l < 16; l++) {
            int blk = l / 8, row = l % 8;
            float x0 = 65.f + blk * 37.5f, y = 27.f + 12.6f * row;
            addOutput(createOutputCentered<BlackJack>(mm2px(Vec(x0 + 11.f, y)), module, SynTHBloKPlayer::TRK_PITCH_OUTPUT + l));
            addOutput(createOutputCentered<BlackJack>(mm2px(Vec(x0 + 21.f, y)), module, SynTHBloKPlayer::TRK_GATE_OUTPUT + l));
            addOutput(createOutputCentered<BlackJack>(mm2px(Vec(x0 + 31.f, y)), module, SynTHBloKPlayer::TRK_VEL_OUTPUT + l));
            led(8 + l * 3 + 0, x0 + 11.f, y - 6.2f);
            led(8 + l * 3 + 1, x0 + 21.f, y - 6.2f);
            led(8 + l * 3 + 2, x0 + 31.f, y - 6.2f);
        }
    }

    void step() override {
        ModuleWidget::step();
        auto* m = dynamic_cast<SynTHBloKPlayer*>(module);
        if (!m) return;
        {
            std::vector<uint8_t> d;
            std::string nm;
            {
                std::lock_guard<std::mutex> g(m->sbox->m);
                if (m->sbox->ready) { d.swap(m->sbox->midi); nm = m->sbox->midiName; m->sbox->ready = false; m->sbox->name = nm; }
            }
            if (!d.empty()) m->loadBytes(d, nm);
        }
        if (++tick < 90) return;
        tick = 0;
        std::string dir;
        { std::lock_guard<std::mutex> g(m->mu); dir = m->watchDir; }
        if (dir.empty()) return;
        try {
            std::string np; double best = 0.0;
            for (const std::string& e : system::getEntries(dir)) {
                if (!system::isFile(e)) continue;
                std::string ext = string::lowercase(system::getExtension(e));
                if (ext != ".mid" && ext != ".midi") continue;
                double t = fileMTime(e);
                if (np.empty() || t > best) { np = e; best = t; }
            }
            if (np.empty()) return;
            uint64_t sz = system::getFileSize(np);
            if (!primed) {
                primed = true; seenPath = np; seenTime = best;
                bool empty; { std::lock_guard<std::mutex> g(m->mu); empty = m->filePath.empty(); }
                if (empty) m->loadFile(np);
                return;
            }
            if (np == seenPath && best == seenTime) return;

            if (pendPath == np && pendTime == best && pendSize == sz) {
                m->loadFile(np);
                seenPath = np; seenTime = best;
                pendPath.clear();
            } else { pendPath = np; pendTime = best; pendSize = sz; }
        } catch (...) {}
    }
    bool primed = false;
    std::string seenPath, pendPath;
    double seenTime = 0.0, pendTime = 0.0;
    uint64_t pendSize = 0;

    void onPathDrop(const event::PathDrop& e) override {
        auto* m = dynamic_cast<SynTHBloKPlayer*>(module);
        if (!m) return;
        bool first = true;
        for (const std::string& p : e.paths) {
            std::string ext = string::lowercase(system::getExtension(p));
            if (ext != ".mid" && ext != ".midi") continue;
            if (first) m->loadFile(p, 0, true);
            else m->loadFile(p, m->nextFreeLane(), false);
            first = false;
        }
        if (!first) { primed = false; e.consume(this); }
    }

    void appendContextMenu(Menu* menu) override {
        addLightMenu(menu, module);
        auto* m = dynamic_cast<SynTHBloKPlayer*>(module);
        if (!m) return;
        menu->addChild(new MenuSeparator);
        menu->addChild(createMenuItem("Load MIDI file...", "", [=]() { playerLoadDialog(m); }));
        menu->addChild(createMenuItem("Choose watch folder...", "", [=]() { if (playerFolderDialog(m)) primed = false; }));
        std::string wd; { std::lock_guard<std::mutex> g(m->mu); wd = m->watchDir; }
        if (!wd.empty()) {
            menu->addChild(createMenuLabel("Watching: " + (wd.size() > 40 ? "..." + wd.substr(wd.size() - 37) : wd)));
            menu->addChild(createMenuItem("Stop watching", "", [=]() { std::lock_guard<std::mutex> g(m->mu); m->watchDir.clear(); }));
        }
        menu->addChild(createBoolMenuItem("Script: each instrument on its own row", "",
            [=]() { return m->spreadScript.load(); },
            [=](bool v) {
                m->spreadScript = v;
                std::vector<uint8_t> d; std::string nm; bool sc = false;
                { std::lock_guard<std::mutex> g(m->mu); for (auto& p : m->parts) if (p.path.empty()) sc = true; if (sc) { d = m->scriptMidi; nm = m->scriptMidiName; } }
                if (sc && !d.empty()) m->loadBytes(d, nm);
            }));
        menu->addChild(createBoolMenuItem("Auto-play new files", "",
            [=]() { std::lock_guard<std::mutex> g(m->mu); return m->autoPlay; },
            [=](bool v) { std::lock_guard<std::mutex> g(m->mu); m->autoPlay = v; }));
        menu->addChild(new MenuSeparator);
        static const int PPQ[5] = {1, 2, 4, 8, 24};
        static const char* PPQN[5] = {"1 per beat (quarters)", "2 per beat (8ths)", "4 per beat (16ths)", "8 per beat (32nds)", "24 per beat (MIDI clock)"};
        menu->addChild(createSubmenuItem("Clock in pulses", "", [=](Menu* sm) {
            for (int i = 0; i < 5; i++) sm->addChild(createCheckMenuItem(PPQN[i], "", [=]() { return m->clkInPpq == PPQ[i]; }, [=]() { m->clkInPpq = PPQ[i]; }));
        }));
        menu->addChild(createSubmenuItem("Clock out pulses", "", [=](Menu* sm) {
            for (int i = 0; i < 5; i++) sm->addChild(createCheckMenuItem(PPQN[i], "", [=]() { return m->clkOutPpq == PPQ[i]; }, [=]() { m->clkOutPpq = PPQ[i]; }));
        }));
        menu->addChild(createMenuItem("Reload current file", "", [=]() {
            std::string p; { std::lock_guard<std::mutex> g(m->mu); p = m->filePath; }
            if (!p.empty()) m->loadFile(p);
        }));
    }
};

Model* modelSynTHBloKPlayer = createModel<WithLight<SynTHBloKPlayer>, SynTHBloKPlayerWidget>("Player");
