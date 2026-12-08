#include "theme.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace kit::theme {

const std::array<Preset, 12>& presets() {
    static const std::array<Preset, 12> list = {{
        {"Ocean", 0xFF2563EB},
        {"Sky", 0xFF0EA5E9},
        {"Teal", 0xFF0D9488},
        {"Forest", 0xFF16A34A},
        {"Lime", 0xFF65A30D},
        {"Amber", 0xFFD97706},
        {"Coral", 0xFFEA580C},
        {"Crimson", 0xFFDC2626},
        {"Rose", 0xFFDB2777},
        {"Violet", 0xFF7C3AED},
        {"Indigo", 0xFF4F46E5},
        {"Graphite", 0xFF64748B},
    }};
    return list;
}

Effective resolve(const Prefs& prefs, const OsSignals& os) {
    Effective e;
    e.dark = prefs.mode == Mode::Dark || (prefs.mode == Mode::System && os.prefersDark);
    e.seed = prefs.seedSource == SeedSource::WindowsAccent && os.accent ? (0xFF000000U | *os.accent) : (0xFF000000U | prefs.seed);
    switch (prefs.contrast) {
        case Contrast::Standard: e.contrastLevel = 0; break;
        case Contrast::Medium: e.contrastLevel = 0.5; break;
        case Contrast::High: e.contrastLevel = 1.0; break;
        case Contrast::System: e.contrastLevel = os.highContrast ? 1.0 : 0.0; break;
    }
    e.motion = prefs.motion == Motion::Full || (prefs.motion == Motion::System && !os.reducedMotion);
    e.boldFocus = prefs.boldFocus || e.contrastLevel >= 1.0;
    e.colorVision = prefs.colorVision;
    switch (prefs.style) {
        case Style::Vibrant: e.variant = mcu::Variant::Vibrant; break;
        case Style::Neutral: e.variant = mcu::Variant::Neutral; break;
        case Style::Expressive: e.variant = mcu::Variant::Expressive; break;
        case Style::Fidelity: e.variant = mcu::Variant::Fidelity; break;
        case Style::Monochrome: e.variant = mcu::Variant::Monochrome; break;
        case Style::Tonal: e.variant = mcu::Variant::TonalSpot; break;
    }
    return e;
}

namespace {
Status status(mcu::Argb base, bool dark) {
    const auto p = mcu::TonalPalette::fromHct(mcu::Hct::fromArgb(base));
    return dark ? Status{p.tone(80), p.tone(20), p.tone(30), p.tone(90)} : Status{p.tone(40), p.tone(100), p.tone(90), p.tone(10)};
}
}  // namespace

Tokens generate(const Effective& e) {
    Tokens t;
    t.effective = e;
    const mcu::DynamicScheme scheme(mcu::Hct::fromArgb(e.seed), e.variant, e.dark, e.contrastLevel);
    for (auto& [name, argb] : mcu::generateRoles(scheme)) {
        std::string key = name;
        for (auto& c : key)
            if (c == '_') c = '-';
        t.roles[key] = argb;
    }
    const bool cvd = e.colorVision != ColorVision::Default;
    const mcu::Argb successBase =
        e.colorVision == ColorVision::Tritan ? 0xFF009E73 : (cvd ? 0xFF0072B2 : mcu::harmonize(0xFF16A34A, e.seed));
    const mcu::Argb warningBase =
        e.colorVision == ColorVision::Tritan ? 0xFFCC79A7 : (cvd ? 0xFFE69F00 : mcu::harmonize(0xFFD97706, e.seed));
    t.success = status(successBase, e.dark);
    t.warning = status(warningBase, e.dark);
    t.danger = (e.colorVision == ColorVision::Protan || e.colorVision == ColorVision::Deutan)
                   ? status(0xFFD55E00, e.dark)
                   : Status{t["error"], t["on-error"], t["error-container"], t["on-error-container"]};
    const std::array<mcu::Argb, 4> base =
        cvd ? std::array<mcu::Argb, 4>{0xFF0072B2, 0xFFE69F00, 0xFF56B4E9, 0xFFD55E00}
            : std::array<mcu::Argb, 4>{t["primary"], t["tertiary"], mcu::harmonize(0xFFD97706, e.seed), mcu::harmonize(0xFF0D9488, e.seed)};
    for (std::size_t i = 0; i < 4; ++i) {
        const auto h = mcu::Hct::fromArgb(base[i]);
        t.series[i] = mcu::Hct::from(h.hue(), std::max(h.chroma(), 40.0), e.dark ? 72.0 : 46.0).argb();
    }
    return t;
}

std::optional<mcu::Argb> parseHex(const std::string& text) {
    std::string s;
    for (char c : text) {
        if (c == '#' || std::isspace(static_cast<unsigned char>(c)) != 0) continue;
        if (std::isxdigit(static_cast<unsigned char>(c)) == 0) return std::nullopt;
        s.push_back(c);
    }
    if (s.size() == 3) s = {s[0], s[0], s[1], s[1], s[2], s[2]};
    if (s.size() != 6) return std::nullopt;
    return 0xFF000000U | static_cast<mcu::Argb>(std::stoul(s, nullptr, 16));
}

std::string toHex(mcu::Argb argb) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "#%06X", argb & 0xFFFFFFU);
    return buf;
}

}  // namespace kit::theme
