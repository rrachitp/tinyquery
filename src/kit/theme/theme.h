#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "mcu.h"

namespace kit::theme {

enum class Mode { System, Light, Dark };
enum class SeedSource { Preset, Custom, WindowsAccent };
enum class Style { Tonal, Vibrant, Neutral, Expressive, Fidelity, Monochrome };
enum class Contrast { System, Standard, Medium, High };
enum class Motion { System, Full, Reduced, None };
enum class ColorVision { Default, Protan, Deutan, Tritan };

struct Preset {
    const char* name;
    mcu::Argb argb;
};

const std::array<Preset, 12>& presets();

struct Prefs {
    Mode mode = Mode::System;
    SeedSource seedSource = SeedSource::Preset;
    mcu::Argb seed = 0xFF2563EB;
    Style style = Style::Tonal;
    Contrast contrast = Contrast::System;
    Motion motion = Motion::System;
    bool boldFocus = false;
    ColorVision colorVision = ColorVision::Default;
};

struct OsSignals {
    bool prefersDark = false;
    std::optional<mcu::Argb> accent;
    bool highContrast = false;
    bool reducedMotion = false;
};

struct Effective {
    bool dark = false;
    mcu::Argb seed = 0xFF2563EB;
    mcu::Variant variant = mcu::Variant::TonalSpot;
    double contrastLevel = 0;
    bool motion = true;
    bool boldFocus = false;
    ColorVision colorVision = ColorVision::Default;
};

struct Status {
    mcu::Argb color, onColor, container, onContainer;
};

struct Tokens {
    Effective effective;
    std::map<std::string, mcu::Argb> roles;
    Status success{};
    Status warning{};
    Status danger{};
    std::array<mcu::Argb, 4> series{};
    [[nodiscard]] mcu::Argb operator[](const std::string& role) const { return roles.at(role); }
};

Effective resolve(const Prefs& prefs, const OsSignals& os);
Tokens generate(const Effective& effective);
std::optional<mcu::Argb> parseHex(const std::string& text);
std::string toHex(mcu::Argb argb);

}  // namespace kit::theme
