#include "ElrsRates.h"

#include <algorithm>
#include <iterator>

namespace {

/// https://www.expresslrs.org/software/mavlink/ on 2027-01-02, "Uplink (with RC)": the sticks may come over the same radio.
/// A rate that there is in two bands carries the same in both
struct Rate
{
    const char *name;
    uint32_t bytesPerSecond;
};
constexpr Rate kRates[] = {
    {"25Hz", 30},          {"50Hz", 60},          {"D50Hz", 60},         {"100Hz", 120},        {"150Hz", 180},
    {"100Hz Full", 220},   {"200Hz", 240},        {"250Hz", 300},        {"D250", 300},         {"DK250", 300},
    {"200Hz Full", 445},   {"500Hz", 595},        {"F500", 595},         {"D500", 595},         {"DK500", 595},
    {"333Hz Full", 735},   {"F1000", 1190},       {"K1000", 1190},       {"K1000 Full", 2215},
};
/// What is left of it where the radio has to repeat: the numbers above are those of a link that loses nothing
constexpr uint32_t kOfHundred = 80;

}  // namespace

QStringList ElrsRates::names()
{
    QStringList result;
    for (const Rate &rate : kRates) {
        result.append(QString::fromLatin1(rate.name));
    }
    return result;
}

uint32_t ElrsRates::bytesPerSecond(const QString &name)
{
    const auto rate = std::find_if(std::begin(kRates), std::end(kRates), [&name](const Rate &one) { return name == QLatin1String(one.name); });
    return rate == std::end(kRates) ? 0 : rate->bytesPerSecond * kOfHundred / 100;
}
