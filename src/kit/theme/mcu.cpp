// Ported from Material Color Utilities (https://github.com/material-foundation/material-color-utilities)
// Copyright 2021 Google LLC. Licensed under the Apache License, Version 2.0.
#include "mcu.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace kit::mcu {

namespace {

constexpr double Pi = std::numbers::pi;

double signum(double v) {
    return v < 0 ? -1 : (v == 0 ? 0 : 1);
}
double lerp(double a, double b, double t) {
    return (1.0 - t) * a + t * b;
}
double clampD(double lo, double hi, double v) {
    return v < lo ? lo : (v > hi ? hi : v);
}
int clampI(int lo, int hi, int v) {
    return v < lo ? lo : (v > hi ? hi : v);
}
double sanitize(double deg) {
    deg = std::fmod(deg, 360.0);
    return deg < 0 ? deg + 360.0 : deg;
}
double jsRound(double v) {
    return std::floor(v + 0.5);
}
double diffDeg(double a, double b) {
    return 180.0 - std::abs(std::abs(a - b) - 180.0);
}
double rotationDir(double from, double to) {
    return sanitize(to - from) <= 180.0 ? 1.0 : -1.0;
}

using Vec3 = std::array<double, 3>;
using Mat3 = std::array<Vec3, 3>;

Vec3 mul(const Vec3& r, const Mat3& m) {
    return {r[0] * m[0][0] + r[1] * m[0][1] + r[2] * m[0][2], r[0] * m[1][0] + r[1] * m[1][1] + r[2] * m[1][2],
            r[0] * m[2][0] + r[1] * m[2][1] + r[2] * m[2][2]};
}

constexpr Mat3 SrgbToXyz = {{{0.41233895, 0.35762064, 0.18051042}, {0.2126, 0.7152, 0.0722}, {0.01932141, 0.11916382, 0.95034478}}};
constexpr Mat3 XyzToSrgb = {{{3.2413774792388685, -1.5376652402851851, -0.49885366846268053},
                             {-0.9691452513005321, 1.8758853451067872, 0.04156585616912061},
                             {0.05562093689691305, -0.20395524564742123, 1.0571799111220335}}};
constexpr Vec3 WhitePoint = {95.047, 100.0, 108.883};

int red(Argb a) {
    return static_cast<int>((a >> 16) & 255);
}
int green(Argb a) {
    return static_cast<int>((a >> 8) & 255);
}
int blue(Argb a) {
    return static_cast<int>(a & 255);
}
Argb fromRgb(int r, int g, int b) {
    return 0xFF000000U | (static_cast<Argb>(r & 255) << 16) | (static_cast<Argb>(g & 255) << 8) | static_cast<Argb>(b & 255);
}
double linearized(int c) {
    const double n = c / 255.0;
    return n <= 0.040449936 ? n / 12.92 * 100.0 : std::pow((n + 0.055) / 1.055, 2.4) * 100.0;
}
int delinearized(double c) {
    const double n = c / 100.0;
    const double d = n <= 0.0031308 ? n * 12.92 : 1.055 * std::pow(n, 1.0 / 2.4) - 0.055;
    const double r = jsRound(d * 255.0);
    if (std::isnan(r)) return 0;
    return clampI(0, 255, static_cast<int>(clampD(-1e9, 1e9, r)));
}
Argb fromLinrgb(const Vec3& l) {
    return fromRgb(delinearized(l[0]), delinearized(l[1]), delinearized(l[2]));
}
Vec3 xyzFromArgb(Argb a) {
    return mul({linearized(red(a)), linearized(green(a)), linearized(blue(a))}, SrgbToXyz);
}
double labF(double t) {
    constexpr double e = 216.0 / 24389.0, k = 24389.0 / 27.0;
    return t > e ? std::pow(t, 1.0 / 3.0) : (k * t + 16) / 116;
}
double labInvf(double ft) {
    constexpr double e = 216.0 / 24389.0, k = 24389.0 / 27.0;
    const double ft3 = ft * ft * ft;
    return ft3 > e ? ft3 : (116 * ft - 16) / k;
}
Vec3 labFromArgb(Argb a) {
    const auto xyz = xyzFromArgb(a);
    const double fx = labF(xyz[0] / WhitePoint[0]), fy = labF(xyz[1] / WhitePoint[1]), fz = labF(xyz[2] / WhitePoint[2]);
    return {116.0 * fy - 16, 500.0 * (fx - fy), 200.0 * (fy - fz)};
}
double lstarFromY(double y) {
    return labF(y / 100.0) * 116.0 - 16.0;
}

struct ViewingConditions {
    double n, aw, nbb, ncb, c, nc, fl, fLRoot, z;
    Vec3 rgbD;
};

const ViewingConditions& defaultVc() {
    static const ViewingConditions vc = [] {
        const auto& xyz = WhitePoint;
        const double la = 200.0 / Pi * yFromLstar(50.0) / 100.0;
        const double rW = xyz[0] * 0.401288 + xyz[1] * 0.650173 + xyz[2] * -0.051461;
        const double gW = xyz[0] * -0.250268 + xyz[1] * 1.204414 + xyz[2] * 0.045854;
        const double bW = xyz[0] * -0.002079 + xyz[1] * 0.048952 + xyz[2] * 0.953127;
        const double f = 0.8 + 2.0 / 10.0;
        const double c = f >= 0.9 ? lerp(0.59, 0.69, (f - 0.9) * 10.0) : lerp(0.525, 0.59, (f - 0.8) * 10.0);
        double d = f * (1.0 - 1.0 / 3.6 * std::exp((-la - 42.0) / 92.0));
        d = d > 1.0 ? 1.0 : (d < 0.0 ? 0.0 : d);
        const Vec3 rgbD = {d * (100.0 / rW) + 1.0 - d, d * (100.0 / gW) + 1.0 - d, d * (100.0 / bW) + 1.0 - d};
        const double k = 1.0 / (5.0 * la + 1.0);
        const double k4 = k * k * k * k;
        const double k4F = 1.0 - k4;
        const double fl = k4 * la + 0.1 * k4F * k4F * std::cbrt(5.0 * la);
        const double n = yFromLstar(50.0) / xyz[1];
        const double z = 1.48 + std::sqrt(n);
        const double nbb = 0.725 / std::pow(n, 0.2);
        const Vec3 factors = {std::pow(fl * rgbD[0] * rW / 100.0, 0.42), std::pow(fl * rgbD[1] * gW / 100.0, 0.42),
                              std::pow(fl * rgbD[2] * bW / 100.0, 0.42)};
        const Vec3 rgbA = {400.0 * factors[0] / (factors[0] + 27.13), 400.0 * factors[1] / (factors[1] + 27.13),
                           400.0 * factors[2] / (factors[2] + 27.13)};
        const double aw = (2.0 * rgbA[0] + rgbA[1] + 0.05 * rgbA[2]) * nbb;
        return ViewingConditions{n, aw, nbb, nbb, c, f, fl, std::pow(fl, 0.25), z, rgbD};
    }();
    return vc;
}

struct Cam {
    double hue, chroma;
};

Cam camFromArgb(Argb argb) {
    const auto& vc = defaultVc();
    const double redL = linearized(red(argb)), greenL = linearized(green(argb)), blueL = linearized(blue(argb));
    const double x = 0.41233895 * redL + 0.35762064 * greenL + 0.18051042 * blueL;
    const double y = 0.2126 * redL + 0.7152 * greenL + 0.0722 * blueL;
    const double z = 0.01932141 * redL + 0.11916382 * greenL + 0.95034478 * blueL;
    const double rC = 0.401288 * x + 0.650173 * y - 0.051461 * z;
    const double gC = -0.250268 * x + 1.204414 * y + 0.045854 * z;
    const double bC = -0.002079 * x + 0.048952 * y + 0.953127 * z;
    const double rD = vc.rgbD[0] * rC, gD = vc.rgbD[1] * gC, bD = vc.rgbD[2] * bC;
    const double rAF = std::pow(vc.fl * std::abs(rD) / 100.0, 0.42);
    const double gAF = std::pow(vc.fl * std::abs(gD) / 100.0, 0.42);
    const double bAF = std::pow(vc.fl * std::abs(bD) / 100.0, 0.42);
    const double rA = signum(rD) * 400.0 * rAF / (rAF + 27.13);
    const double gA = signum(gD) * 400.0 * gAF / (gAF + 27.13);
    const double bA = signum(bD) * 400.0 * bAF / (bAF + 27.13);
    const double a = (11.0 * rA + -12.0 * gA + bA) / 11.0;
    const double b = (rA + gA - 2.0 * bA) / 9.0;
    const double u = (20.0 * rA + 20.0 * gA + 21.0 * bA) / 20.0;
    const double p2 = (40.0 * rA + 20.0 * gA + bA) / 20.0;
    const double hue = sanitize(std::atan2(b, a) * 180.0 / Pi);
    const double ac = p2 * vc.nbb;
    const double j = 100.0 * std::pow(ac / vc.aw, vc.c * vc.z);
    const double huePrime = hue < 20.14 ? hue + 360 : hue;
    const double eHue = 0.25 * (std::cos(huePrime * Pi / 180.0 + 2.0) + 3.8);
    const double p1 = 50000.0 / 13.0 * eHue * vc.nc * vc.ncb;
    const double t = p1 * std::sqrt(a * a + b * b) / (u + 0.305);
    const double alpha = std::pow(t, 0.9) * std::pow(1.64 - std::pow(0.29, vc.n), 0.73);
    return {hue, alpha * std::sqrt(j / 100.0)};
}

constexpr Mat3 ScaledDiscountFromLinrgb = {{{0.001200833568784504, 0.002389694492170889, 0.0002795742885861124},
                                            {0.0005891086651375999, 0.0029785502573438758, 0.0003270666104008398},
                                            {0.00010146692491640572, 0.0005364214359186694, 0.0032979401770712076}}};
constexpr Mat3 LinrgbFromScaledDiscount = {{{1373.2198709594231, -1100.4251190754821, -7.278681089101213},
                                            {-271.815969077903, 559.6580465940733, -32.46047482791194},
                                            {1.9622899599665666, -57.173814538844006, 308.7233197812385}}};
constexpr Vec3 YFromLinrgb = {0.2126, 0.7152, 0.0722};
constexpr std::array<double, 255> CriticalPlanes = {
    0.015176349177441876, 0.045529047532325624, 0.07588174588720938, 0.10623444424209313, 0.13658714259697685, 0.16693984095186062,
    0.19729253930674434,  0.2276452376616281,   0.2579979360165119,  0.28835063437139563, 0.3188300904430532,  0.350925934958123,
    0.3848314933096426,   0.42057480301049466,  0.458183274052838,   0.4976837250274023,  0.5391024159806381,  0.5824650784040898,
    0.6277969426914107,   0.6751227633498623,   0.7244668422128921,  0.775853049866786,   0.829304845476233,   0.8848452951698498,
    0.942497089126609,    1.0022825574869039,   1.0642236851973577,  1.1283421258858297,  1.1946592148522128,  1.2631959812511864,
    1.3339731595349034,   1.407011200216447,    1.4823302800086415,  1.5599503113873272,  1.6398909516233677,  1.7221716113234105,
    1.8068114625156377,   1.8938294463134073,   1.9832442801866852,  2.075074464868551,   2.1693382909216234,  2.2660538449872063,
    2.36523901573795,     2.4669114995532007,   2.5710888059345764,  2.6777882626779785,  2.7870270208169257,  2.898822059350997,
    3.0131901897720907,   3.1301480604002863,   3.2497121605402226,  3.3718988244681087,  3.4967242352587946,  3.624204428461639,
    3.754355295633311,    3.887192587735158,    4.022731918402185,   4.160988767090289,   4.301978482107941,   4.445716283538092,
    4.592217266055746,    4.741496401646282,    4.893568542229298,   5.048448422192488,   5.20615066083972,    5.3666897647573375,
    5.5300801301023865,   5.696336044816294,    5.865471690767354,   6.037501145825082,   6.212438385869475,   6.390297286737924,
    6.571091626112461,    6.7548350853498045,   6.941541251256611,   7.131223617812143,   7.323895587840543,   7.5195704746346665,
    7.7182615035334345,   7.919981813454504,    8.124744458384042,   8.332562408825165,   8.543448553206703,   8.757415699253682,
    8.974476575321063,    9.194643831691977,    9.417930041841839,   9.644347703669503,   9.873909240696694,   10.106627003236781,
    10.342513269534024,   10.58158024687427,    10.8238400726681,    11.069304815507364,  11.317986476196008,  11.569896988756009,
    11.825048221409341,   12.083451977536606,   12.345119996613247,  12.610063955123938,  12.878295467455942,  13.149826086772048,
    13.42466730586372,    13.702830557985108,   13.984327217668513,  14.269168601521828,  14.55736596900856,   14.848930523210871,
    15.143873411576273,   15.44220572664832,    15.743938506781891,  16.04908273684337,   16.35764934889634,   16.66964922287304,
    16.985093187232053,   17.30399201960269,    17.62635644741625,   17.95219714852476,   18.281524751807332,  18.614349837764564,
    18.95068293910138,    19.290534541298456,   19.633915083172692,  19.98083495742689,   20.331304511189067,  20.685334046541502,
    21.042933821039977,   21.404114048223256,   21.76888489811322,   22.137256497705877,  22.50923893145328,   22.884842241736916,
    23.264076429332462,   23.6469514538663,     24.033477234264016,  24.42366364919083,   24.817520537484558,  25.21505769858089,
    25.61628489293138,    26.021211842414342,   26.429848230738664,  26.842203703840827,  27.258287870275353,  27.678110301598522,
    28.10168053274597,    28.529008062403893,   28.96010235337422,   29.39497283293396,   29.83362889318845,   30.276079891419332,
    30.722335150426627,   31.172403958865512,   31.62629557157785,   32.08401920991837,   32.54558406207592,   33.010999283389665,
    33.4802739966603,     33.953417292456834,   34.430438229418264,  34.911345834551085,  35.39614910352207,   35.88485700094671,
    36.37747846067349,    36.87402238606382,    37.37449765026789,   37.87891309649659,   38.38727753828926,   38.89959975977785,
    39.41588851594697,    39.93615253289054,    40.460400508064545,  40.98864111053629,   41.520882981230194,  42.05713473317016,
    42.597404951718396,   43.141702194811224,   43.6900349931913,    44.24241185063697,   44.798841244188324,  45.35933162437017,
    45.92389141541209,    46.49252901546552,    47.065252796817916,  47.64207110610409,   48.22299226451468,   48.808024568002054,
    49.3971762874833,     49.9904556690408,     50.587870934119984,  51.189430279724725,  51.79514187861014,   52.40501387947288,
    53.0190544071392,     53.637271562750364,   54.259673423945976,  54.88626804504493,   55.517063457223934,  56.15206766869424,
    56.79128866487574,    57.43473440856916,    58.08241284012621,   58.734331877617365,  59.39049941699807,   60.05092333227251,
    60.715611475655585,   61.38457167773311,    62.057811747619894,  62.7353394731159,    63.417162620860914,  64.10328893648692,
    64.79372614476921,    65.48848194977529,    66.18756403501224,   66.89098006357258,   67.59873767827808,   68.31084450182222,
    69.02730813691093,    69.74813616640164,    70.47333615344107,   71.20291564160104,   71.93688215501312,   72.67524319850172,
    73.41800625771542,    74.16517879925733,    74.9167682708136,    75.67278210128072,   76.43322770089146,   77.1981124613393,
    77.96744375590167,    78.74122893956174,    79.51947534912904,   80.30219030335869,   81.08938110306934,   81.88105503125999,
    82.67721935322541,    83.4778813166706,     84.28304815182372,   85.09272707154808,   85.90692527145302,   86.72564993000343,
    87.54890820862819,    88.3767072518277,     89.2090541872801,    90.04595612594655,   90.88742016217518,   91.73345337380438,
    92.58406282226491,    93.43925555268066,    94.29903859396902,   95.16341895893969,   96.03240364439274,   96.9059996312159,
    97.78421388448044,    98.6670533535366,     99.55452497210776,
};

double sanitizeRadians(double a) {
    return std::fmod(a + Pi * 8, Pi * 2);
}
double trueDelinearized(double c) {
    const double n = c / 100.0;
    return (n <= 0.0031308 ? n * 12.92 : 1.055 * std::pow(n, 1.0 / 2.4) - 0.055) * 255.0;
}
double chromaticAdaptation(double c) {
    const double af = std::pow(std::abs(c), 0.42);
    return signum(c) * 400.0 * af / (af + 27.13);
}
double hueOf(const Vec3& linrgb) {
    const auto sd = mul(linrgb, ScaledDiscountFromLinrgb);
    const double rA = chromaticAdaptation(sd[0]), gA = chromaticAdaptation(sd[1]), bA = chromaticAdaptation(sd[2]);
    return std::atan2((rA + gA - 2.0 * bA) / 9.0, (11.0 * rA + -12.0 * gA + bA) / 11.0);
}
bool cyclic(double a, double b, double c) {
    return sanitizeRadians(b - a) < sanitizeRadians(c - a);
}
Vec3 lerpPoint(const Vec3& s, double t, const Vec3& e) {
    return {s[0] + (e[0] - s[0]) * t, s[1] + (e[1] - s[1]) * t, s[2] + (e[2] - s[2]) * t};
}
Vec3 setCoordinate(const Vec3& s, double coord, const Vec3& e, int axis) {
    const auto ax = static_cast<std::size_t>(axis);
    return lerpPoint(s, (coord - s[ax]) / (e[ax] - s[ax]), e);
}
bool bounded(double x) {
    return x >= 0.0 && x <= 100.0;
}
Vec3 nthVertex(double y, int n) {
    const double kR = YFromLinrgb[0], kG = YFromLinrgb[1], kB = YFromLinrgb[2];
    const double ca = n % 4 <= 1 ? 0.0 : 100.0;
    const double cb = n % 2 == 0 ? 0.0 : 100.0;
    if (n < 4) {
        const double r = (y - ca * kG - cb * kB) / kR;
        return bounded(r) ? Vec3{r, ca, cb} : Vec3{-1, -1, -1};
    }
    if (n < 8) {
        const double g = (y - cb * kR - ca * kB) / kG;
        return bounded(g) ? Vec3{cb, g, ca} : Vec3{-1, -1, -1};
    }
    const double b = (y - ca * kR - cb * kG) / kB;
    return bounded(b) ? Vec3{ca, cb, b} : Vec3{-1, -1, -1};
}
std::pair<Vec3, Vec3> bisectToSegment(double y, double target) {
    Vec3 left = {-1, -1, -1}, right = left;
    double leftHue = 0, rightHue = 0;
    bool initialized = false, uncut = true;
    for (int n = 0; n < 12; ++n) {
        const auto mid = nthVertex(y, n);
        if (mid[0] < 0) continue;
        const double midHue = hueOf(mid);
        if (!initialized) {
            left = right = mid;
            leftHue = rightHue = midHue;
            initialized = true;
            continue;
        }
        if (uncut || cyclic(leftHue, midHue, rightHue)) {
            uncut = false;
            if (cyclic(leftHue, target, midHue)) {
                right = mid;
                rightHue = midHue;
            } else {
                left = mid;
                leftHue = midHue;
            }
        }
    }
    return {left, right};
}
Vec3 bisectToLimit(double y, double target) {
    auto [left, right] = bisectToSegment(y, target);
    double leftHue = hueOf(left);
    for (int axis = 0; axis < 3; ++axis) {
        const auto ax = static_cast<std::size_t>(axis);
        if (left[ax] == right[ax]) continue;
        int lPlane = 0, rPlane = 0;
        if (left[ax] < right[ax]) {
            lPlane = static_cast<int>(std::floor(trueDelinearized(left[ax]) - 0.5));
            rPlane = static_cast<int>(std::ceil(trueDelinearized(right[ax]) - 0.5));
        } else {
            lPlane = static_cast<int>(std::ceil(trueDelinearized(left[ax]) - 0.5));
            rPlane = static_cast<int>(std::floor(trueDelinearized(right[ax]) - 0.5));
        }
        for (int i = 0; i < 8; ++i) {
            if (std::abs(rPlane - lPlane) <= 1) break;
            const int mPlane = static_cast<int>(std::floor((lPlane + rPlane) / 2.0));
            const auto mid = setCoordinate(left, CriticalPlanes[static_cast<std::size_t>(mPlane)], right, axis);
            const double midHue = hueOf(mid);
            if (cyclic(leftHue, target, midHue)) {
                right = mid;
                rPlane = mPlane;
            } else {
                left = mid;
                leftHue = midHue;
                lPlane = mPlane;
            }
        }
    }
    return {(left[0] + right[0]) / 2, (left[1] + right[1]) / 2, (left[2] + right[2]) / 2};
}
double inverseChromaticAdaptation(double adapted) {
    const double a = std::abs(adapted);
    const double base = std::max(0.0, 27.13 * a / (400.0 - a));
    return signum(adapted) * std::pow(base, 1.0 / 0.42);
}
Argb findResultByJ(double hueRadians, double chroma, double y) {
    double j = std::sqrt(y) * 11.0;
    const auto& vc = defaultVc();
    const double tInner = 1 / std::pow(1.64 - std::pow(0.29, vc.n), 0.73);
    const double eHue = 0.25 * (std::cos(hueRadians + 2.0) + 3.8);
    const double p1 = eHue * (50000.0 / 13.0) * vc.nc * vc.ncb;
    const double hSin = std::sin(hueRadians), hCos = std::cos(hueRadians);
    for (int round = 0; round < 5; ++round) {
        const double jn = j / 100.0;
        const double alpha = chroma == 0.0 || j == 0.0 ? 0.0 : chroma / std::sqrt(jn);
        const double t = std::pow(alpha * tInner, 1.0 / 0.9);
        const double ac = vc.aw * std::pow(jn, 1.0 / vc.c / vc.z);
        const double p2 = ac / vc.nbb;
        const double gamma = 23.0 * (p2 + 0.305) * t / (23.0 * p1 + 11 * t * hCos + 108.0 * t * hSin);
        const double a = gamma * hCos, b = gamma * hSin;
        const double rA = (460.0 * p2 + 451.0 * a + 288.0 * b) / 1403.0;
        const double gA = (460.0 * p2 - 891.0 * a - 261.0 * b) / 1403.0;
        const double bA = (460.0 * p2 - 220.0 * a - 6300.0 * b) / 1403.0;
        const auto lin =
            mul({inverseChromaticAdaptation(rA), inverseChromaticAdaptation(gA), inverseChromaticAdaptation(bA)}, LinrgbFromScaledDiscount);
        if (lin[0] < 0 || lin[1] < 0 || lin[2] < 0) return 0;
        const double fnj = YFromLinrgb[0] * lin[0] + YFromLinrgb[1] * lin[1] + YFromLinrgb[2] * lin[2];
        if (fnj <= 0) return 0;
        if (round == 4 || std::abs(fnj - y) < 0.002) {
            if (lin[0] > 100.01 || lin[1] > 100.01 || lin[2] > 100.01) return 0;
            return fromLinrgb(lin);
        }
        j -= (fnj - y) * j / (2 * fnj);
    }
    return 0;
}
Argb solve(double hue, double chroma, double lstar) {
    if (chroma < 0.0001 || lstar < 0.0001 || lstar > 99.9999) return argbFromLstar(lstar);
    hue = sanitize(hue);
    const double hr = hue / 180 * Pi;
    const double y = yFromLstar(lstar);
    const Argb exact = findResultByJ(hr, chroma, y);
    return exact != 0 ? exact : fromLinrgb(bisectToLimit(y, hr));
}

}  // namespace

double yFromLstar(double lstar) {
    return 100.0 * labInvf((lstar + 16.0) / 116.0);
}
double lstarFromArgb(Argb argb) {
    return 116.0 * labF(xyzFromArgb(argb)[1] / 100.0) - 16.0;
}
Argb argbFromLstar(double lstar) {
    const int c = delinearized(yFromLstar(lstar));
    return fromRgb(c, c, c);
}

Hct::Hct(Argb argb) : argb_(argb) {
    const auto cam = camFromArgb(argb);
    hue_ = cam.hue;
    chroma_ = cam.chroma;
    tone_ = lstarFromArgb(argb);
}
Hct Hct::from(double hue, double chroma, double tone) {
    return Hct(solve(hue, chroma, tone));
}
Hct Hct::fromArgb(Argb argb) {
    return Hct(argb);
}

namespace {
bool isYellow(double hue) {
    return hue >= 105 && hue < 125;
}

}  // namespace

TonalPalette TonalPalette::fromHueAndChroma(double hue, double chroma) {
    return TonalPalette(hue, chroma);
}
TonalPalette TonalPalette::fromHct(const Hct& hct) {
    return TonalPalette(hct.hue(), hct.chroma());
}

Argb TonalPalette::tone(double t) const {
    if (auto it = cache_.find(t); it != cache_.end()) return it->second;
    Argb argb = 0;
    if (t == 99 && isYellow(hue_)) {
        const Argb a = tone(98), b = tone(100);
        argb = fromRgb(static_cast<int>(jsRound((red(a) + red(b)) / 2.0)), static_cast<int>(jsRound((green(a) + green(b)) / 2.0)),
                       static_cast<int>(jsRound((blue(a) + blue(b)) / 2.0)));
    } else {
        argb = Hct::from(hue_, chroma_, t).argb();
    }
    cache_[t] = argb;
    return argb;
}

namespace {
double ratioOfYs(double y1, double y2) {
    const double lighter = y1 > y2 ? y1 : y2;
    const double darker = lighter == y2 ? y1 : y2;
    return (lighter + 5.0) / (darker + 5.0);
}
double ratioOfTones(double a, double b) {
    return ratioOfYs(yFromLstar(clampD(0, 100, a)), yFromLstar(clampD(0, 100, b)));
}
double lighterTone(double tone, double ratio) {
    if (tone < 0.0 || tone > 100.0) return -1.0;
    const double darkY = yFromLstar(tone);
    const double lightY = ratio * (darkY + 5.0) - 5.0;
    const double real = ratioOfYs(lightY, darkY);
    if (real < ratio && std::abs(real - ratio) > 0.04) return -1;
    const double v = lstarFromY(lightY) + 0.4;
    return v < 0 || v > 100 ? -1 : v;
}
double darkerTone(double tone, double ratio) {
    if (tone < 0.0 || tone > 100.0) return -1.0;
    const double lightY = yFromLstar(tone);
    const double darkY = (lightY + 5.0) / ratio - 5.0;
    const double real = ratioOfYs(lightY, darkY);
    if (real < ratio && std::abs(real - ratio) > 0.04) return -1;
    const double v = lstarFromY(darkY) - 0.4;
    return v < 0 || v > 100 ? -1 : v;
}
double lighterUnsafe(double t, double r) {
    const double s = lighterTone(t, r);
    return s < 0 ? 100.0 : s;
}
double darkerUnsafe(double t, double r) {
    const double s = darkerTone(t, r);
    return s < 0 ? 0.0 : s;
}

bool isDisliked(const Hct& h) {
    const double hue = jsRound(h.hue()), chroma = jsRound(h.chroma()), tone = jsRound(h.tone());
    return hue >= 90.0 && hue <= 111.0 && chroma > 16.0 && tone < 65.0;
}
Hct fixIfDisliked(const Hct& h) {
    return isDisliked(h) ? Hct::from(h.hue(), h.chroma(), 70.0) : h;
}

double rawTemperature(const Hct& c) {
    const auto lab = labFromArgb(c.argb());
    const double hue = sanitize(std::atan2(lab[2], lab[1]) * 180.0 / Pi);
    const double chroma = std::sqrt(lab[1] * lab[1] + lab[2] * lab[2]);
    return -0.5 + 0.02 * std::pow(chroma, 1.07) * std::cos(sanitize(hue - 50.0) * Pi / 180.0);
}

Hct complement(const Hct& input) {
    std::vector<Hct> byHue;
    for (int h = 0; h <= 360; ++h) byHue.push_back(Hct::from(static_cast<double>(h), input.chroma(), input.tone()));
    std::vector<std::pair<double, std::size_t>> temps;
    std::vector<double> tempByHue(byHue.size());
    for (std::size_t i = 0; i < byHue.size(); ++i) tempByHue[i] = rawTemperature(byHue[i]);
    const double inputTemp = rawTemperature(input);
    std::vector<std::pair<double, std::ptrdiff_t>> all;
    for (std::size_t i = 0; i < byHue.size(); ++i) all.emplace_back(tempByHue[i], static_cast<std::ptrdiff_t>(i));
    all.emplace_back(inputTemp, -1);
    std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    auto hctAt = [&](std::ptrdiff_t i) -> const Hct& { return i < 0 ? input : byHue[static_cast<std::size_t>(i)]; };
    const auto coldest = all.front();
    const auto warmest = all.back();
    const double coldestHue = hctAt(coldest.second).hue(), warmestHue = hctAt(warmest.second).hue();
    const double range = warmest.first - coldest.first;
    auto between = [](double a, double lo, double hi) { return lo < hi ? lo <= a && a <= hi : lo <= a || a <= hi; };
    const bool startColdToWarm = between(input.hue(), coldestHue, warmestHue);
    const double startHue = startColdToWarm ? warmestHue : coldestHue;
    const double endHue = startColdToWarm ? coldestHue : warmestHue;
    double smallest = 1000.0;
    std::size_t answer = static_cast<std::size_t>(jsRound(input.hue()));
    const double inputRel = range == 0.0 ? 0.5 : (inputTemp - coldest.first) / range;
    const double target = 1.0 - inputRel;
    for (int add = 0; add <= 360; ++add) {
        const double hue = sanitize(startHue + static_cast<double>(add));
        if (!between(hue, startHue, endHue)) continue;
        const auto idx = static_cast<std::size_t>(jsRound(hue));
        const double rel = (tempByHue[idx] - coldest.first) / range;
        const double error = std::abs(target - rel);
        if (error < smallest) {
            smallest = error;
            answer = idx;
        }
    }
    return byHue[answer];
}

double rotatedHue(const Hct& s, const std::array<double, 9>& bp, const std::array<double, 9>& rot) {
    double rotation = s.hue();
    for (std::size_t i = 0; i < 8; ++i) {
        if (s.hue() >= bp[i] && s.hue() < bp[i + 1]) {
            rotation = sanitize(rot[i]);
            break;
        }
    }
    return sanitize(s.hue() + rotation);
}

TonalPalette P(double h, double c) {
    return TonalPalette::fromHueAndChroma(h, c);
}

struct Palettes {
    TonalPalette p, s, t, n, nv;
};

Palettes makePalettes(const Hct& src, Variant v) {
    const double h = src.hue(), c = src.chroma();
    switch (v) {
        case Variant::Monochrome: return {P(h, 0), P(h, 0), P(h, 0), P(h, 0), P(h, 0)};
        case Variant::Neutral: return {P(h, 12), P(h, 8), P(h, 16), P(h, 2), P(h, 2)};
        case Variant::Vibrant:
            return {P(h, 200), P(rotatedHue(src, {0, 41, 61, 101, 131, 181, 251, 301, 360}, {18, 15, 10, 12, 15, 18, 15, 12, 12}), 24),
                    P(rotatedHue(src, {0, 41, 61, 101, 131, 181, 251, 301, 360}, {35, 30, 20, 25, 30, 35, 30, 25, 25}), 32), P(h, 10),
                    P(h, 12)};
        case Variant::Expressive:
            return {P(sanitize(h + 240), 40),
                    P(rotatedHue(src, {0, 21, 51, 121, 151, 191, 271, 321, 360}, {45, 95, 45, 20, 45, 90, 45, 45, 45}), 24),
                    P(rotatedHue(src, {0, 21, 51, 121, 151, 191, 271, 321, 360}, {120, 120, 20, 45, 20, 15, 20, 120, 120}), 32),
                    P(sanitize(h + 15), 8), P(sanitize(h + 15), 12)};
        case Variant::Fidelity:
            return {P(h, c), P(h, std::max(c - 32.0, c * 0.5)), TonalPalette::fromHct(fixIfDisliked(complement(src))), P(h, c / 8.0),
                    P(h, c / 8.0 + 4.0)};
        case Variant::TonalSpot:
        default: return {P(h, 36), P(h, 16), P(sanitize(h + 60), 24), P(h, 6), P(h, 8)};
    }
}

}  // namespace

DynamicScheme::DynamicScheme(const Hct& src, Variant v, bool dark, double contrast)
    : source(src),
      variant(v),
      isDark(dark),
      contrastLevel(contrast),
      primary(P(0, 0)),
      secondary(P(0, 0)),
      tertiary(P(0, 0)),
      neutral(P(0, 0)),
      neutralVariant(P(0, 0)),
      error(P(25.0, 84.0)) {
    auto p = makePalettes(src, v);
    primary = p.p;
    secondary = p.s;
    tertiary = p.t;
    neutral = p.n;
    neutralVariant = p.nv;
}

double contrastRatio(Argb a, Argb b) {
    return ratioOfYs(xyzFromArgb(a)[1], xyzFromArgb(b)[1]);
}

Argb harmonize(Argb design, Argb source) {
    const auto from = Hct::fromArgb(design);
    const auto to = Hct::fromArgb(source);
    const double rotation = std::min(diffDeg(from.hue(), to.hue()) * 0.5, 15.0);
    return Hct::from(sanitize(from.hue() + rotation * rotationDir(from.hue(), to.hue())), from.chroma(), from.tone()).argb();
}

// ---- Dynamic colours (2021 spec) ----
namespace {

struct Curve {
    double low, normal, medium, high;
    [[nodiscard]] double get(double c) const {
        if (c <= -1.0) return low;
        if (c < 0.0) return lerp(low, normal, c + 1);
        if (c < 0.5) return lerp(normal, medium, c / 0.5);
        if (c < 1.0) return lerp(medium, high, (c - 0.5) / 0.5);
        return high;
    }
};

struct DC;
using PaletteFn = std::function<const TonalPalette&(const DynamicScheme&)>;
using ToneFn = std::function<double(const DynamicScheme&)>;
using DcFn = std::function<const DC*(const DynamicScheme&)>;
struct Pair {
    const DC* a;
    const DC* b;
    double delta;
    bool stayTogether;
};

struct DC {
    std::string name;
    PaletteFn palette;
    ToneFn tone;
    bool isBackground = false;
    DcFn background;
    DcFn secondBackground;
    std::optional<Curve> curve;
    std::function<Pair()> pair;

    [[nodiscard]] double getTone(const DynamicScheme& s) const;
    [[nodiscard]] Argb argb(const DynamicScheme& s) const { return palette(s).tone(getTone(s)); }
};

bool prefersLight(double tone) {
    return jsRound(tone) < 60.0;
}

double foregroundTone(double bg, double ratio) {
    const double lt = lighterUnsafe(bg, ratio), dt = darkerUnsafe(bg, ratio);
    const double lr = ratioOfTones(lt, bg), dr = ratioOfTones(dt, bg);
    if (prefersLight(bg)) {
        const bool negligible = std::abs(lr - dr) < 0.1 && lr < ratio && dr < ratio;
        return lr >= ratio || lr >= dr || negligible ? lt : dt;
    }
    return dr >= ratio || dr >= lr ? dt : lt;
}

double DC::getTone(const DynamicScheme& s) const {
    const bool decreasing = s.contrastLevel < 0;
    if (pair) {
        const auto p = pair();
        const DC& nearer = *p.a;
        const DC& farther = *p.b;
        const bool amNearer = name == nearer.name;
        const double dir = s.isDark ? 1 : -1;
        double n = nearer.tone(s), f = farther.tone(s);
        if (background && nearer.curve && farther.curve) {
            const double bg = background(s)->getTone(s);
            const double nc = nearer.curve->get(s.contrastLevel), fc = farther.curve->get(s.contrastLevel);
            if (ratioOfTones(bg, n) < nc) n = foregroundTone(bg, nc);
            if (ratioOfTones(bg, f) < fc) f = foregroundTone(bg, fc);
            if (decreasing) {
                n = foregroundTone(bg, nc);
                f = foregroundTone(bg, fc);
            }
        }
        if ((f - n) * dir < p.delta) {
            f = clampD(0, 100, n + p.delta * dir);
            if ((f - n) * dir < p.delta) n = clampD(0, 100, f - p.delta * dir);
        }
        if (n >= 50 && n < 60) {
            if (dir > 0) {
                n = 60;
                f = std::max(f, n + p.delta * dir);
            } else {
                n = 49;
                f = std::min(f, n + p.delta * dir);
            }
        } else if (f >= 50 && f < 60) {
            if (p.stayTogether) {
                if (dir > 0) {
                    n = 60;
                    f = std::max(f, n + p.delta * dir);
                } else {
                    n = 49;
                    f = std::min(f, n + p.delta * dir);
                }
            } else {
                f = dir > 0 ? 60 : 49;
            }
        }
        return amNearer ? n : f;
    }
    double answer = tone(s);
    if (!background || !curve) return answer;
    const double bgTone = background(s)->getTone(s);
    const double desired = curve->get(s.contrastLevel);
    if (ratioOfTones(bgTone, answer) < desired) answer = foregroundTone(bgTone, desired);
    if (decreasing) answer = foregroundTone(bgTone, desired);
    if (isBackground && answer >= 50 && answer < 60) answer = ratioOfTones(49, bgTone) >= desired ? 49 : 60;
    if (!secondBackground) return answer;
    const double b1 = background(s)->getTone(s), b2 = secondBackground(s)->getTone(s);
    const double upper = std::max(b1, b2), lower = std::min(b1, b2);
    if (ratioOfTones(upper, answer) >= desired && ratioOfTones(lower, answer) >= desired) return answer;
    const double lo = lighterTone(upper, desired), dk = darkerTone(lower, desired);
    int available = 0;
    double only = 0;
    if (lo != -1) {
        ++available;
        only = lo;
    }
    if (dk != -1) {
        ++available;
        only = dk;
    }
    if (prefersLight(b1) || prefersLight(b2)) return lo < 0 ? 100 : lo;
    if (available == 1) return only;
    return dk < 0 ? 0 : dk;
}

double findDesiredChromaByTone(double hue, double chroma, double tone, bool byDecreasingTone) {
    double answer = tone;
    Hct closest = Hct::from(hue, chroma, tone);
    if (closest.chroma() < chroma) {
        double peak = closest.chroma();
        while (closest.chroma() < chroma) {
            answer += byDecreasingTone ? -1.0 : 1.0;
            const Hct potential = Hct::from(hue, chroma, answer);
            if (peak > potential.chroma() || std::abs(potential.chroma() - chroma) < 0.4) break;
            if (std::abs(potential.chroma() - chroma) < std::abs(closest.chroma() - chroma)) closest = potential;
            peak = std::max(peak, potential.chroma());
        }
    }
    return answer;
}

bool fid(const DynamicScheme& s) {
    return s.variant == Variant::Fidelity;
}
bool mono(const DynamicScheme& s) {
    return s.variant == Variant::Monochrome;
}

struct Registry {
    std::map<std::string, DC> colors;
    std::vector<std::string> order;
    const DC* get(const std::string& n) const { return &colors.at(n); }
    void add(DC c) {
        order.push_back(c.name);
        colors.emplace(c.name, std::move(c));
    }
};

void buildRegistry(Registry& r) {
    Registry* self = &r;
    auto N = [](const DynamicScheme& s) -> const TonalPalette& { return s.neutral; };
    auto NV = [](const DynamicScheme& s) -> const TonalPalette& { return s.neutralVariant; };
    auto Pp = [](const DynamicScheme& s) -> const TonalPalette& { return s.primary; };
    auto Sp = [](const DynamicScheme& s) -> const TonalPalette& { return s.secondary; };
    auto Tp = [](const DynamicScheme& s) -> const TonalPalette& { return s.tertiary; };
    auto Ep = [](const DynamicScheme& s) -> const TonalPalette& { return s.error; };
    auto ref = [self](const char* n) { return [self, name = std::string(n)](const DynamicScheme&) { return self->get(name); }; };
    DcFn highest = [self](const DynamicScheme& s) { return self->get(s.isDark ? "surface_bright" : "surface_dim"); };
    auto pairOf = [self](const char* a, const char* b) {
        return [self, a = std::string(a), b = std::string(b)] { return Pair{self->get(a), self->get(b), 10, false}; };
    };
    auto bg = [&](const char* n, PaletteFn p, ToneFn t) { r.add(DC{n, std::move(p), std::move(t), true, {}, {}, std::nullopt, {}}); };
    auto fg = [&](const char* n, PaletteFn p, ToneFn t, DcFn b, Curve c) {
        r.add(DC{n, std::move(p), std::move(t), false, std::move(b), {}, c, {}});
    };

    bg("background", N, [](auto& s) { return s.isDark ? 6.0 : 98.0; });
    fg("on_background", N, [](auto& s) { return s.isDark ? 90.0 : 10.0; }, ref("background"), {3, 3, 4.5, 7});
    bg("surface", N, [](auto& s) { return s.isDark ? 6.0 : 98.0; });
    bg("surface_dim", N, [](auto& s) { return s.isDark ? 6.0 : Curve{87, 87, 80, 75}.get(s.contrastLevel); });
    bg("surface_bright", N, [](auto& s) { return s.isDark ? Curve{24, 24, 29, 34}.get(s.contrastLevel) : 98.0; });
    bg("surface_container_lowest", N, [](auto& s) { return s.isDark ? Curve{4, 4, 2, 0}.get(s.contrastLevel) : 100.0; });
    bg("surface_container_low", N,
       [](auto& s) { return s.isDark ? Curve{10, 10, 11, 12}.get(s.contrastLevel) : Curve{96, 96, 96, 95}.get(s.contrastLevel); });
    bg("surface_container", N,
       [](auto& s) { return s.isDark ? Curve{12, 12, 16, 20}.get(s.contrastLevel) : Curve{94, 94, 92, 90}.get(s.contrastLevel); });
    bg("surface_container_high", N,
       [](auto& s) { return s.isDark ? Curve{17, 17, 21, 25}.get(s.contrastLevel) : Curve{92, 92, 88, 85}.get(s.contrastLevel); });
    bg("surface_container_highest", N,
       [](auto& s) { return s.isDark ? Curve{22, 22, 26, 30}.get(s.contrastLevel) : Curve{90, 90, 84, 80}.get(s.contrastLevel); });
    fg("on_surface", N, [](auto& s) { return s.isDark ? 90.0 : 10.0; }, highest, {4.5, 7, 11, 21});
    bg("surface_variant", NV, [](auto& s) { return s.isDark ? 30.0 : 90.0; });
    fg("on_surface_variant", NV, [](auto& s) { return s.isDark ? 80.0 : 30.0; }, highest, {3, 4.5, 7, 11});
    bg("inverse_surface", N, [](auto& s) { return s.isDark ? 90.0 : 20.0; });
    fg("inverse_on_surface", N, [](auto& s) { return s.isDark ? 20.0 : 95.0; }, ref("inverse_surface"), {4.5, 7, 11, 21});
    fg("outline", NV, [](auto& s) { return s.isDark ? 60.0 : 50.0; }, highest, {1.5, 3, 4.5, 7});
    fg("outline_variant", NV, [](auto& s) { return s.isDark ? 30.0 : 80.0; }, highest, {1, 1, 3, 4.5});
    r.add(DC{"shadow", N, [](auto&) { return 0.0; }, false, {}, {}, std::nullopt, {}});
    r.add(DC{"scrim", N, [](auto&) { return 0.0; }, false, {}, {}, std::nullopt, {}});
    bg("surface_tint", Pp, [](auto& s) { return s.isDark ? 80.0 : 40.0; });

    auto accent = [&](const char* name, const char* container, const PaletteFn& pal, ToneFn tone, ToneFn containerTone) {
        r.add(DC{name, pal, std::move(tone), true, highest, {}, Curve{3, 4.5, 7, 7}, pairOf(container, name)});
        r.add(DC{container, pal, std::move(containerTone), true, highest, {}, Curve{1, 1, 3, 4.5}, pairOf(container, name)});
    };
    accent(
        "primary", "primary_container", Pp, [](auto& s) { return mono(s) ? (s.isDark ? 100.0 : 0.0) : (s.isDark ? 80.0 : 40.0); },
        [](auto& s) { return fid(s)    ? s.source.tone()
                             : mono(s) ? (s.isDark ? 85.0 : 25.0)
                                       : (s.isDark ? 30.0 : 90.0); });
    fg("on_primary", Pp, [](auto& s) { return mono(s) ? (s.isDark ? 10.0 : 90.0) : (s.isDark ? 20.0 : 100.0); }, ref("primary"),
       {4.5, 7, 11, 21});
    fg("on_primary_container", Pp,
       [self](auto& s) {
           return fid(s)    ? foregroundTone(self->get("primary_container")->tone(s), 4.5)
                  : mono(s) ? (s.isDark ? 0.0 : 100.0)
                            : (s.isDark ? 90.0 : 30.0);
       },
       ref("primary_container"), {3, 4.5, 7, 11});
    fg("inverse_primary", Pp, [](auto& s) { return s.isDark ? 40.0 : 80.0; }, ref("inverse_surface"), {3, 4.5, 7, 7});
    accent(
        "secondary", "secondary_container", Sp, [](auto& s) { return s.isDark ? 80.0 : 40.0; },
        [](auto& s) {
            const double initial = s.isDark ? 30.0 : 90.0;
            if (mono(s)) return s.isDark ? 30.0 : 85.0;
            return !fid(s) ? initial : findDesiredChromaByTone(s.secondary.hue(), s.secondary.chroma(), initial, !s.isDark);
        });
    fg("on_secondary", Sp, [](auto& s) { return mono(s) ? (s.isDark ? 10.0 : 100.0) : (s.isDark ? 20.0 : 100.0); }, ref("secondary"),
       {4.5, 7, 11, 21});
    fg("on_secondary_container", Sp,
       [self](auto& s) {
           return mono(s)   ? (s.isDark ? 90.0 : 10.0)
                  : !fid(s) ? (s.isDark ? 90.0 : 30.0)
                            : foregroundTone(self->get("secondary_container")->tone(s), 4.5);
       },
       ref("secondary_container"), {3, 4.5, 7, 11});
    accent(
        "tertiary", "tertiary_container", Tp, [](auto& s) { return mono(s) ? (s.isDark ? 90.0 : 25.0) : (s.isDark ? 80.0 : 40.0); },
        [](auto& s) {
            if (mono(s)) return s.isDark ? 60.0 : 49.0;
            if (!fid(s)) return s.isDark ? 30.0 : 90.0;
            return fixIfDisliked(Hct::fromArgb(s.tertiary.tone(s.source.tone()))).tone();
        });
    fg("on_tertiary", Tp, [](auto& s) { return mono(s) ? (s.isDark ? 10.0 : 90.0) : (s.isDark ? 20.0 : 100.0); }, ref("tertiary"),
       {4.5, 7, 11, 21});
    fg("on_tertiary_container", Tp,
       [self](auto& s) {
           return mono(s)   ? (s.isDark ? 0.0 : 100.0)
                  : !fid(s) ? (s.isDark ? 90.0 : 30.0)
                            : foregroundTone(self->get("tertiary_container")->tone(s), 4.5);
       },
       ref("tertiary_container"), {3, 4.5, 7, 11});
    accent("error", "error_container", Ep, [](auto& s) { return s.isDark ? 80.0 : 40.0; }, [](auto& s) { return s.isDark ? 30.0 : 90.0; });
    fg("on_error", Ep, [](auto& s) { return s.isDark ? 20.0 : 100.0; }, ref("error"), {4.5, 7, 11, 21});
    fg("on_error_container", Ep, [](auto& s) { return mono(s) ? (s.isDark ? 90.0 : 10.0) : (s.isDark ? 90.0 : 30.0); },
       ref("error_container"), {3, 4.5, 7, 11});
}

const Registry& registry() {
    static Registry reg;
    static const bool built = (buildRegistry(reg), true);
    (void)built;
    return reg;
}

}  // namespace

std::vector<std::string> roleNames() {
    return registry().order;
}

std::map<std::string, Argb> generateRoles(const DynamicScheme& scheme) {
    std::map<std::string, Argb> out;
    for (const auto& name : registry().order) out[name] = registry().get(name)->argb(scheme);
    return out;
}

}  // namespace kit::mcu
