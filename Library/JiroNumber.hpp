#pragma once
// 太鼓さん次郎が読める長さに収めた数値 (#MEASURE の分数・#BPMCHANGE の値)
#include "TjaDocument.hpp"
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

// 次郎は #MEASURE の値を命令名の後の 10 文字 (空白を含む) までしか読まないので、空白の後 9 文字に収まる分数にする。
// 収まらない時は連分数で近い分数を選ぶ (呼ぶ側は、書いた値に合わせて BPM を決め直して時間を保つ)
inline std::pair<int64_t, int64_t> JiroFraction(int64_t n, int64_t d) {
    if (d < 0) { n = -n; d = -d; }
    if (d == 0) { return { 0, 1 }; }
    if (const int64_t g = std::gcd(n < 0 ? -n : n, d); g > 1) { n /= g; d /= g; }     // tja::Reduce は負の値を 0 にするので使わない
    auto fits = [](int64_t a, int64_t b) { return (std::to_string(a) + "/" + std::to_string(b)).size() <= 9; };
    if (fits(n, d)) { return { n, d }; }
    const int64_t sign = n < 0 ? -1 : 1;
    int64_t x = n < 0 ? -n : n, y = d, p0 = 0, q0 = 1, p1 = 1, q1 = 0;
    std::pair<int64_t, int64_t> best{ sign * std::max<int64_t>(1, (int64_t)std::llround((double)x / (double)y)), 1 };
    while (y != 0) {
        const int64_t q = x / y, p2 = q * p1 + p0, q2 = q * q1 + q0;
        if (!fits(sign * p2, q2)) { break; }
        if (p2 != 0) { best = { sign * p2, q2 }; }
        p0 = p1; q0 = q1; p1 = p2; q1 = q2;
        const int64_t t = x % y; x = y; y = t;
    }
    return best;
}
// 小数の値を、次郎が読める長さ (9 文字) の整数の分数にする。割り切れる値 (4/3 なども) はそのまま、収まらない時は近い分数
inline std::pair<int64_t, int64_t> JiroRational(double v) {
    if (!std::isfinite(v)) { return { 0, 1 }; }
    auto fits = [](int64_t a, int64_t b) { return (std::to_string(a) + "/" + std::to_string(b)).size() <= 9; };
    const int64_t sign = v < 0 ? -1 : 1;
    const double x0 = std::abs(v);
    // 連分数の近似分数を順に作り、ほぼ一致したら止める (9 文字に収まる最後のものを使う)
    int64_t p0 = 0, q0 = 1, p1 = 1, q1 = 0;
    std::pair<int64_t, int64_t> best{ sign * (int64_t)std::llround(x0), 1 };
    double x = x0;
    for (int i = 0; i < 40; ++i) {
        const double a = std::floor(x);
        if (a > 9e15) { break; }
        const int64_t ai = (int64_t)a, p2 = ai * p1 + p0, q2 = ai * q1 + q0;
        if (q2 <= 0 || !fits(sign * p2, q2)) { break; }
        best = { sign * p2, q2 };
        if (std::abs((double)p2 / (double)q2 - x0) <= 1e-12 * std::max(1.0, x0)) { break; }
        p0 = p1; q0 = q1; p1 = p2; q1 = q2;
        const double frac = x - a;
        if (frac < 1e-15) { break; }
        x = 1.0 / frac;
    }
    if (best.first == 0 && v != 0) { best = { sign, std::max<int64_t>(1, (int64_t)std::llround(1.0 / x0)) }; }
    return best;
}
// 次郎は #BPMCHANGE の値を命令名の後の 8 文字 (空白を含む) までしか読まないので、7 文字に収める
inline std::string JiroBpm(double v, size_t maxLength = 7) {
    for (int precision = 6; precision >= 0; --precision) {
        std::string text = std::format("{:.{}f}", v, precision);
        if (text.find('.') != std::string::npos) { while (text.back() == '0') { text.pop_back(); } if (text.back() == '.') { text.pop_back(); } }
        if (text == "-0") { text = "0"; }
        if (text.size() <= maxLength) { return text; }
    }
    return std::format("{:.0f}", v);
}
