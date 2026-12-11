#pragma once

#include <QtGlobal>
#include <chrono>

// Process-wide time base for comparing frames and encoder samples. Unrelated
// to UTC and valid only inside this process.
inline qint64 monotonicSampleTimeNs()
{
    using Clock = std::chrono::steady_clock;
    static const auto origin = Clock::now();
    return 1 + std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - origin).count();
}
