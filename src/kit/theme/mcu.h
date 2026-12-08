// Ported from Material Color Utilities (https://github.com/material-foundation/material-color-utilities)
// Copyright 2021 Google LLC. Licensed under the Apache License, Version 2.0.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kit::mcu {

using Argb = std::uint32_t;

double lstarFromArgb(Argb argb);
double yFromLstar(double lstar);
Argb argbFromLstar(double lstar);
double contrastRatio(Argb a, Argb b);

class Hct {
public:
    static Hct from(double hue, double chroma, double tone);
    static Hct fromArgb(Argb argb);
    [[nodiscard]] Argb argb() const { return argb_; }
    [[nodiscard]] double hue() const { return hue_; }
    [[nodiscard]] double chroma() const { return chroma_; }
    [[nodiscard]] double tone() const { return tone_; }

private:
    explicit Hct(Argb argb);
    Argb argb_;
    double hue_;
    double chroma_;
    double tone_;
};

class TonalPalette {
public:
    static TonalPalette fromHueAndChroma(double hue, double chroma);
    static TonalPalette fromHct(const Hct& hct);
    [[nodiscard]] Argb tone(double tone) const;
    [[nodiscard]] double hue() const { return hue_; }
    [[nodiscard]] double chroma() const { return chroma_; }

private:
    TonalPalette(double hue, double chroma) : hue_(hue), chroma_(chroma) {}
    double hue_;
    double chroma_;
    mutable std::map<double, Argb> cache_;
};

enum class Variant { Monochrome, Neutral, TonalSpot, Vibrant, Expressive, Fidelity };

struct DynamicScheme {
    DynamicScheme(const Hct& source, Variant variant, bool isDark, double contrastLevel);
    Hct source;
    Variant variant;
    bool isDark;
    double contrastLevel;
    TonalPalette primary;
    TonalPalette secondary;
    TonalPalette tertiary;
    TonalPalette neutral;
    TonalPalette neutralVariant;
    TonalPalette error;
};

std::vector<std::string> roleNames();
std::map<std::string, Argb> generateRoles(const DynamicScheme& scheme);
Argb harmonize(Argb design, Argb source);

}  // namespace kit::mcu
