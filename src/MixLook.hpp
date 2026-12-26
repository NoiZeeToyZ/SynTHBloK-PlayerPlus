#pragma once
#include "JackRings.hpp"
#include <functional>
namespace {
namespace mixlook {
namespace oled {
using namespace ::oled;
inline NVGcolor acc(int a = 255) { return ::oled::shift(nvgRGBA(0xff, 0x7a, 0x00, a)); }
}
typedef BlackJack PTJack;
struct PTRandBtn : app::ParamWidget {};
template <class M>
struct PTLoopArrow : app::ParamWidget {
    float flash = 0.f;
    int dir = 1;
};
#include "NztLook.hpp"
#include "NztWordKey.hpp"
static void mixKey(NVGcontext* vg, widget::Widget* w, FsKey& k, NVGcolor col, bool on, const char* label) {
    NztAccentOff none;
    const Vec s(w->box.size.x - 1.f, w->box.size.y - 1.f);
    nvgSave(vg);
    nvgTranslate(vg, 0.5f, 0.5f);
    k.run(w, on ? 1.f : 0.f);
    k.paint(vg, s, FsKey::off(col), nztsoft::hot(col, 0.1f), 1.6f);
    nztsoft::text(vg, s.x * 0.5f, s.y * 0.5f + k.dip(), 6.f, on ? nztsoft::inkOn(col) : nztsoft::hot(col, 0.15f), label);
    nvgRestore(vg);
}
}
}
