#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <algorithm>

namespace synthblok {

struct MidiNoteEvt {
    double  t;
    uint8_t lane;
    uint8_t note;
    uint8_t vel;
    bool    on;
};

struct MidiSong {
    std::vector<MidiNoteEvt> ev;
    std::vector<double>      clock;
    std::vector<std::string> laneNames;
    std::vector<uint8_t>     laneDrum;
    int    lanes  = 0;
    double length = 0.0;
    double bpm    = 120.0;
    int    ppq    = 480;
    std::string name;
    std::string warn;
};

namespace detail {
struct Reader {
    const uint8_t* p; size_t n; size_t i = 0; bool bad = false;
    Reader(const uint8_t* d, size_t len) : p(d), n(len) {}
    bool has(size_t k) const { return i + k <= n; }
    uint8_t u8() { if (i >= n) { bad = true; return 0; } return p[i++]; }
    uint32_t u16() { uint32_t a = u8(); return (a << 8) | u8(); }
    uint32_t u32() { uint32_t a = u16(); return (a << 16) | u16(); }
    uint32_t vlq() {
        uint32_t v = 0;
        for (int k = 0; k < 4; k++) {
            uint8_t b = u8();
            v = (v << 7) | (b & 0x7f);
            if (!(b & 0x80)) break;
        }
        return v;
    }
};
struct RawNote { uint64_t tick; uint8_t ch, note, vel; bool on; };
struct Tempo   { uint64_t tick; uint32_t us; };
struct Track   { std::vector<RawNote> notes; std::string name; };
}

inline bool parseMidi(const uint8_t* data, size_t len, MidiSong& out, std::string& err) {
    using namespace detail;
    out = MidiSong();
    Reader r(data, len);
    if (len < 14 || data[0] != 'M' || data[1] != 'T' || data[2] != 'h' || data[3] != 'd') {
        err = "Not a MIDI file"; return false;
    }
    r.i = 4;
    uint32_t hlen = r.u32();
    uint32_t format = r.u16();
    uint32_t ntrks = r.u16();
    uint32_t division = r.u16();
    if (hlen > 6) r.i += hlen - 6;
    if (division & 0x8000) { err = "SMPTE time division is not supported"; return false; }
    if (division == 0) { err = "Bad time division"; return false; }
    int ppq = (int) division;

    std::vector<Track> tracks;
    std::vector<Tempo> tempos;
    uint64_t maxTick = 0;

    for (uint32_t t = 0; t < ntrks; t++) {
        if (!r.has(8)) break;
        uint8_t id[4]; for (int k = 0; k < 4; k++) id[k] = r.u8();
        uint32_t clen = r.u32();
        size_t end = std::min(r.n, r.i + (size_t) clen);
        if (!(id[0]=='M' && id[1]=='T' && id[2]=='r' && id[3]=='k')) { r.i = end; continue; }
        Track tr;
        uint64_t tick = 0; uint8_t status = 0;
        while (r.i < end && !r.bad) {
            tick += r.vlq();
            if (r.i >= end) break;
            uint8_t b = r.p[r.i];
            if (b & 0x80) { status = b; r.i++; }
            else if (status == 0) { break; }
            if (status == 0xFF) {
                uint8_t type = r.u8(); uint32_t ml = r.vlq();
                size_t me = std::min(end, r.i + (size_t) ml);
                if (type == 0x51 && ml == 3 && r.i + 3 <= end) {
                    uint32_t us = ((uint32_t) r.p[r.i] << 16) | ((uint32_t) r.p[r.i+1] << 8) | r.p[r.i+2];
                    if (us > 0) tempos.push_back({tick, us});
                } else if (type == 0x03 && tr.name.empty()) {
                    tr.name.assign((const char*) r.p + r.i, (size_t)(me - r.i));
                }
                r.i = me;
                if (type == 0x2F) break;
            } else if (status == 0xF0 || status == 0xF7) {
                uint32_t sl = r.vlq(); r.i = std::min(end, r.i + (size_t) sl);
            } else {
                uint8_t hi = status & 0xF0, ch = status & 0x0F;
                if (hi == 0xC0 || hi == 0xD0) { r.u8(); }
                else {
                    uint8_t d1 = r.u8(), d2 = r.u8();
                    if (hi == 0x90 && d2 > 0) tr.notes.push_back({tick, ch, d1, d2, true});
                    else if (hi == 0x80 || hi == 0x90) tr.notes.push_back({tick, ch, d1, d2, false});
                }
            }
            if (tick > maxTick) maxTick = tick;
        }
        r.i = end;
        tracks.push_back(std::move(tr));
    }
    if (tracks.empty()) { err = "No tracks found"; return false; }

    std::vector<int> withNotes;
    for (size_t t = 0; t < tracks.size(); t++) if (!tracks[t].notes.empty()) withNotes.push_back((int) t);
    if (withNotes.empty()) { err = "No notes in file"; return false; }

    struct LaneKey { int track; int ch; };
    std::vector<LaneKey> keys;
    bool byChannel = (format == 0) || withNotes.size() == 1;
    if (byChannel) {
        bool seen[16] = {false};
        for (int t : withNotes) for (auto& n : tracks[t].notes) seen[n.ch] = true;
        for (int c = 0; c < 16; c++) if (seen[c]) keys.push_back({-1, c});
    } else {
        for (int t : withNotes) keys.push_back({t, -1});
    }
    if (keys.size() > 16) { out.warn = "More than 16 tracks, extra ones ignored"; keys.resize(16); }
    out.lanes = (int) keys.size();
    for (auto& k : keys) {
        bool dr = k.ch == 9;
        if (k.track >= 0) { dr = true; for (auto& n : tracks[k.track].notes) if (n.ch != 9) { dr = false; break; } }
        out.laneDrum.push_back(dr ? 1 : 0);
        if (k.track >= 0) {
            std::string nm = tracks[k.track].name;
            if (nm.empty()) nm = "Track " + std::to_string(k.track + 1);
            out.laneNames.push_back(nm);
        } else {
            out.laneNames.push_back("Ch " + std::to_string(k.ch + 1));
        }
    }

    std::sort(tempos.begin(), tempos.end(), [](const Tempo& a, const Tempo& b){ return a.tick < b.tick; });
    if (tempos.empty() || tempos[0].tick > 0) tempos.insert(tempos.begin(), {0, 500000});
    out.bpm = 60000000.0 / tempos[0].us;
    std::vector<double> segStartSec(tempos.size(), 0.0);
    for (size_t k = 1; k < tempos.size(); k++)
        segStartSec[k] = segStartSec[k-1] + (double)(tempos[k].tick - tempos[k-1].tick) * tempos[k-1].us / 1e6 / ppq;
    auto toSec = [&](uint64_t tk) {
        size_t k = 0;
        while (k + 1 < tempos.size() && tempos[k+1].tick <= tk) k++;
        return segStartSec[k] + (double)(tk - tempos[k].tick) * tempos[k].us / 1e6 / ppq;
    };

    for (size_t li = 0; li < keys.size(); li++) {
        auto collect = [&](const Track& tr) {
            for (auto& n : tr.notes) {
                if (keys[li].ch >= 0 && n.ch != keys[li].ch) continue;
                out.ev.push_back({toSec(n.tick), (uint8_t) li, n.note, n.vel, n.on});
            }
        };
        if (keys[li].track >= 0) collect(tracks[keys[li].track]);
        else for (int t : withNotes) collect(tracks[t]);
    }
    std::stable_sort(out.ev.begin(), out.ev.end(), [](const MidiNoteEvt& a, const MidiNoteEvt& b) {
        if (a.t != b.t) return a.t < b.t;
        return (int) a.on < (int) b.on;
    });

    uint64_t barTicks = (uint64_t) ppq * 4;
    uint64_t lastNote = 0;
    for (int t : withNotes) for (auto& n : tracks[t].notes) lastNote = std::max(lastNote, n.tick);
    lastNote = std::max(lastNote, maxTick);
    uint64_t endTick = ((lastNote + barTicks - 1) / barTicks) * barTicks;
    if (endTick == 0) endTick = barTicks;
    out.length = toSec(endTick);

    uint64_t step = std::max<uint64_t>(1, ppq / 4);
    for (uint64_t tk = 0; tk < endTick; tk += step) out.clock.push_back(toSec(tk));

    out.ppq = ppq;
    return true;
}

namespace detail {
inline const char* drumName(int n) {
    switch (n) {
        case 35: return "KICK B";
        case 36: return "KICK";
        case 37: return "RIM";
        case 38: return "SNARE";
        case 40: return "SNARE B";
        case 39: return "CLAP";
        case 42: return "CL HAT";
        case 44: return "PED HAT";
        case 46: return "OP HAT";
        case 41: return "TOM FLR";
        case 43: return "TOM LO";
        case 45: return "TOM MID";
        case 47: return "TOM MD2";
        case 48: return "TOM HI";
        case 50: return "TOM HI2";
        case 49: return "CRASH";
        case 57: return "CRASH 2";
        case 52: return "CHINA";
        case 55: return "SPLASH";
        case 51: return "RIDE";
        case 53: return "RIDE BL";
        case 59: return "RIDE 2";
        case 54: return "TAMB";
        case 56: return "COWBELL";
        case 75: return "CLAVE";
        default: return nullptr;
    }
}
inline int drumFamily(int n) {
    switch (n) {
        case 35: case 36: return 0;
        case 38: case 40: return 1;
        case 37: case 39: return 2;
        case 42: case 44: return 3;
        case 46: return 4;
        case 41: case 43: case 45: case 47: case 48: case 50: return 5;
        case 49: case 51: case 52: case 53: case 55: case 57: case 59: return 6;
        default: return 7;
    }
}
inline const char* familyName(int f) {
    static const char* nm[8] = {"KICK", "SNARE", "RIM CLAP", "CL HAT", "OP HAT", "TOMS", "CYMBAL", "PERC"};
    return nm[f & 7];
}
inline std::string shortName(const std::string& s, size_t k) {
    std::string w;
    for (char c : s) { if (c == ' ' || c == '_') { if (!w.empty()) break; continue; } w += c; }
    if (w.empty()) w = s;
    if (w.size() > k) w = w.substr(0, k);
    return w;
}
}

inline bool spreadSong(MidiSong& s, int maxRows = 16) {
    using namespace detail;
    int L = s.lanes;
    if (L <= 0 || s.ev.empty()) return false;
    if ((int) s.laneDrum.size() < L) s.laneDrum.resize(L, 0);
    std::vector<int> voiceOf(s.ev.size(), 0), voices(L, 1);
    std::vector<int> drumNotes[16];
    for (int l = 0; l < L && l < 16; l++) {
        if (s.laneDrum[l]) {
            bool seen[128] = {false};
            for (auto& e : s.ev) if (e.lane == l && e.on) seen[e.note & 127] = true;
            for (int n = 0; n < 128; n++) if (seen[n]) drumNotes[l].push_back(n);
            continue;
        }
        std::vector<int> act;
        std::vector<double> actT;
        std::vector<int> actV;
        int top = 1;
        for (size_t i = 0; i < s.ev.size(); i++) {
            const auto& e = s.ev[i];
            if (e.lane != l) continue;
            if (e.on) {
                int v = 0;
                bool chord = false;
                for (size_t k = 0; k < act.size(); k++) if (e.t - actT[k] < 0.03) chord = true;
                if (chord) {
                    bool used[8] = {false};
                    for (size_t k = 0; k < act.size(); k++) if (actV[k] < 8) used[actV[k]] = true;
                    v = 0; while (v < 7 && used[v]) v++;
                }
                act.push_back(e.note); actT.push_back(e.t); actV.push_back(v);
                voiceOf[i] = v; top = std::max(top, v + 1);
            } else {
                int v = 0;
                for (size_t k = 0; k < act.size(); k++) if (act[k] == e.note) {
                    v = actV[k]; act.erase(act.begin() + k); actT.erase(actT.begin() + k); actV.erase(actV.begin() + k); break;
                }
                voiceOf[i] = v;
            }
        }
        voices[l] = top;
    }
    for (int level = 0; level < 3; level++) {
        for (int pass = 0; pass < 64; pass++) {
            std::vector<std::pair<std::string, std::vector<int>>> rows;
            std::vector<int> rowOf(L * 136, -1);
            auto key = [&](int l, int sub) { return l * 136 + sub; };
            int drumRowStart = -1;
            int famRow[8], noteRow[128];
            for (int k = 0; k < 8; k++) famRow[k] = -1;
            for (int k = 0; k < 128; k++) noteRow[k] = -1;
            for (int l = 0; l < L && l < 16; l++) {
                std::string nm = l < (int) s.laneNames.size() ? s.laneNames[l] : "";
                if (s.laneDrum[l]) {
                    if (level > 0 && drumRowStart < 0) {
                        std::vector<int> all;
                        bool seen[128] = {false};
                        for (int q = 0; q < L && q < 16; q++) if (s.laneDrum[q]) for (int n : drumNotes[q]) if (!seen[n]) { seen[n] = true; all.push_back(n); }
                        std::sort(all.begin(), all.end(), [](int a, int b) { return drumFamily(a) != drumFamily(b) ? drumFamily(a) < drumFamily(b) : a > b; });
                        drumRowStart = (int) rows.size();
                        for (int n : all) {
                            if (level == 1) {
                                const char* dn = drumName(n);
                                noteRow[n] = (int) rows.size();
                                rows.push_back({dn ? std::string(dn) : "DRUM " + std::to_string(n), {}});
                            } else {
                                int f = drumFamily(n);
                                if (famRow[f] < 0) { famRow[f] = (int) rows.size(); rows.push_back({familyName(f), {}}); }
                            }
                        }
                    }
                    std::vector<int> ord = drumNotes[l];
                    std::stable_sort(ord.begin(), ord.end(), [](int a, int b) { return drumFamily(a) < drumFamily(b); });
                    for (int n : ord) {
                        int r = -1;
                        if (level == 0) {
                            const char* dn = drumName(n);
                            std::string rn = shortName(nm, 3) + " " + (dn ? std::string(dn) : "N" + std::to_string(n));
                            r = (int) rows.size(); rows.push_back({rn, {}});
                        } else if (level == 1) {
                            if (noteRow[n] < 0) {
                                const char* dn = drumName(n);
                                noteRow[n] = (int) rows.size();
                                rows.push_back({dn ? std::string(dn) : "DRUM " + std::to_string(n), {}});
                            }
                            r = noteRow[n];
                        } else {
                            int f = drumFamily(n);
                            if (famRow[f] < 0) { famRow[f] = (int) rows.size(); rows.push_back({familyName(f), {}}); }
                            r = famRow[f];
                        }
                        if (drumRowStart < 0) drumRowStart = r;
                        rowOf[key(l, 8 + n)] = r;
                    }
                } else {
                    int V = voices[l];
                    for (int v = 0; v < V; v++) {
                        std::string rn = V > 1 ? shortName(nm, 6) + " " + std::to_string(v + 1) : nm;
                        rowOf[key(l, v)] = (int) rows.size();
                        rows.push_back({rn, {}});
                    }
                }
            }
            if ((int) rows.size() > maxRows && level < 2) break;
            if ((int) rows.size() > maxRows) {
                int best = -1;
                for (int l = 0; l < L; l++) if (!s.laneDrum[l] && voices[l] > 1 && (best < 0 || voices[l] > voices[best])) best = l;
                if (best >= 0) { voices[best]--; continue; }
            }
            if ((int) rows.size() <= L && level == 0) return false;
            std::vector<MidiNoteEvt> out;
            out.reserve(s.ev.size());
            for (size_t i = 0; i < s.ev.size(); i++) {
                MidiNoteEvt e = s.ev[i];
                int l = e.lane;
                int r = s.laneDrum[l] ? rowOf[key(l, 8 + (e.note & 127))] : rowOf[key(l, std::min(voiceOf[i], voices[l] - 1))];
                if (r < 0 || r >= maxRows) continue;
                e.lane = (uint8_t) r;
                out.push_back(e);
            }
            int n = std::min((int) rows.size(), maxRows);
            if ((int) rows.size() > maxRows) s.warn = "More than 16 parts, extra ones dropped";
            s.ev.swap(out);
            s.lanes = n;
            s.laneNames.clear();
            for (int k = 0; k < n; k++) s.laneNames.push_back(rows[k].first);
            s.laneDrum.assign(n, 0);
            return true;
        }
    }
    return false;
}

}
