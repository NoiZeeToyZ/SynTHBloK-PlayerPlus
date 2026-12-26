#pragma once
static const NVGcolor kNztSnow = nvgRGB(0xe6, 0xe6, 0xe6);
static void nztGlass(NVGcontext* vg, float w, float h) {
    nvgBeginPath(vg);
    nvgRoundedRect(vg, 0.f, 0.f, w, h, 2.f);
    nvgFillColorRaw(vg, nvgRGB(0x08, 0x08, 0x08));
    nvgFill(vg);
    nvgBeginPath(vg);
}
struct FsWord : FsCap {
    void drawLayer(const DrawArgs& args, int layer) override {
        NztKeepDark dark;
        app::ParamWidget::drawLayer(args, layer);
        if (layer != 1) return;
        NztAccentOff none;
        const bool on = lit(), held = !latch && setTo < 0 && nztsoft::Key::held(this);
        const NVGcolor org = nvgRGB(0xff, 0x7a, 0x00), hot = keyTint ? nztsoft::hot(keyCol, 0.1f) : org;
        const NVGcolor ink = on ? nztsoft::inkOn(keyTint ? keyCol : org) : keyTint ? nztsoft::hot(keyCol, 0.15f) : nvgRGB(0xd6, 0xd6, 0xd6);
        cap.run(this, on ? 1.f : 0.f, held);
        cap.paint(args.vg, box.size, FsKey::off(keyTint ? keyCol : kFsGrey), hot);
        if (module && jack >= 0 && module->inputs[jack].isConnected()) nztsoft::dot(args.vg, box.size.x - 2.6f, 2.6f + cap.dip(), ink);
        nztsoft::text(args.vg, box.size.x * 0.5f, box.size.y * 0.5f + cap.dip(), fontSize, ink, label);
    }
};
