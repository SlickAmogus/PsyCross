#include "PsyX_ReferenceXA.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace {

constexpr int kTaps = 128;
constexpr int kFirstTap = -63;
constexpr double kCutoff = 0.45;
constexpr double kKaiserBeta = 10.0;
constexpr double kPi = 3.141592653589793238462643383279502884;

/* Compact polyphase windowed-sinc table for arbitrary loose WAV / FMV rates
 * (e.g., 44.1 kHz, 48 kHz, 22.05 kHz voice overrides). Native PSX XA rates
 * (37800 / 18900 Hz) always use the exact 128-tap rational tables above. */
constexpr int kArbTaps = 32;
constexpr int kArbFirstTap = -15;
constexpr uint32_t kArbPhases = 1024u;
constexpr double kArbCutoff = 0.45;
constexpr double kArbKaiserBeta = 8.0;

struct StereoFrame
{
    double left;
    double right;
};

double BesselI0(double x)
{
    const double y = x * x * 0.25;
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 64; ++k)
    {
        term *= y / static_cast<double>(k * k);
        sum += term;
        if (term <= sum * 1.0e-17)
            break;
    }
    return sum;
}

double Sinc(double x)
{
    if (x == 0.0)
        return 1.0;
    const double angle = kPi * x;
    return std::sin(angle) / angle;
}

std::vector<double> BuildCoefficientTable(uint32_t numerator)
{
    std::vector<double> coefficients(static_cast<size_t>(numerator) * kTaps);
    const double windowDenominator = BesselI0(kKaiserBeta);

    for (uint32_t phase = 0; phase < numerator; ++phase)
    {
        const double fraction =
            static_cast<double>(phase) / static_cast<double>(numerator);
        double sum = 0.0;
        for (int tap = 0; tap < kTaps; ++tap)
        {
            const double offset = static_cast<double>(kFirstTap + tap);
            const double distance = fraction - offset;
            const double normalized = distance / 64.0;
            double coefficient = 0.0;
            if (std::abs(normalized) < 1.0)
            {
                const double window = BesselI0(
                    kKaiserBeta * std::sqrt(1.0 - normalized * normalized)) /
                    windowDenominator;
                coefficient = 2.0 * kCutoff *
                              Sinc(2.0 * kCutoff * distance) * window;
            }
            coefficients[static_cast<size_t>(phase) * kTaps + tap] = coefficient;
            sum += coefficient;
        }

        const double invSum = 1.0 / sum;
        for (int tap = 0; tap < kTaps; ++tap)
            coefficients[static_cast<size_t>(phase) * kTaps + tap] *= invSum;
    }
    return coefficients;
}

/* Process-wide immutable coefficient tables:
 * - 37800 Hz -> 176400 Hz (14 phases) / 352800 Hz (28 phases)
 * - 18900 Hz -> 176400 Hz (28 phases) / 352800 Hz (56 phases)
 * Caching these statically avoids recomputing BesselI0 on every Reset(). */
const double* CachedCoefficients(uint32_t numerator)
{
    if (numerator == 14u)
    {
        static const std::vector<double> kTable14 = BuildCoefficientTable(14u);
        return kTable14.data();
    }
    if (numerator == 28u)
    {
        static const std::vector<double> kTable28 = BuildCoefficientTable(28u);
        return kTable28.data();
    }
    static const std::vector<double> kTable56 = BuildCoefficientTable(56u);
    return kTable56.data();
}

std::vector<double> BuildArbitraryCoefficientTable()
{
    std::vector<double> coefficients(static_cast<size_t>(kArbPhases) * kArbTaps);
    const double windowDenominator = BesselI0(kArbKaiserBeta);
    const double halfWidth = static_cast<double>(kArbTaps) * 0.5;

    for (uint32_t phase = 0; phase < kArbPhases; ++phase)
    {
        const double fraction =
            static_cast<double>(phase) / static_cast<double>(kArbPhases);
        double sum = 0.0;
        for (int tap = 0; tap < kArbTaps; ++tap)
        {
            const double offset = static_cast<double>(kArbFirstTap + tap);
            const double distance = fraction - offset;
            const double normalized = distance / halfWidth;
            double coefficient = 0.0;
            if (std::abs(normalized) < 1.0)
            {
                const double window = BesselI0(
                    kArbKaiserBeta * std::sqrt(1.0 - normalized * normalized)) /
                    windowDenominator;
                coefficient = 2.0 * kArbCutoff *
                              Sinc(2.0 * kArbCutoff * distance) * window;
            }
            coefficients[static_cast<size_t>(phase) * kArbTaps + tap] = coefficient;
            sum += coefficient;
        }
        const double invSum = 1.0 / sum;
        for (int tap = 0; tap < kArbTaps; ++tap)
            coefficients[static_cast<size_t>(phase) * kArbTaps + tap] *= invSum;
    }
    return coefficients;
}

const double* CachedArbitraryCoefficients()
{
    static const std::vector<double> kArbTable = BuildArbitraryCoefficientTable();
    return kArbTable.data();
}

} // namespace

struct PsyX_ReferenceXA
{
    uint32_t outputRateHz = PSYX_REFERENCEXA_OUTPUT_RATE_HZ;
    uint32_t sourceRateHz = 0;
    uint32_t channels = 0;
    uint32_t numerator = 0;
    uint32_t denominator = 3;
    int taps = kTaps;
    int firstTap = kFirstTap;
    bool arbitraryRate = false;
    uint64_t inputFrames = 0;
    uint64_t generatedFrames = 0;
    uint64_t pulledFrames = 0;
    uint64_t inputBase = 0;
    bool finished = false;
    const double* coefficients = nullptr;

    /* Power-of-two circular input buffer (replaces std::deque so convolution
     * reads contiguous memory with zero per-sample heap churn). */
    std::vector<StereoFrame> ring;
    size_t ringMask = 0;
    size_t ringHead = 0;
    size_t ringCount = 0;
};

namespace {

bool ValidFormat(uint32_t sourceRateHz, uint32_t channels)
{
    return sourceRateHz >= 8000u && sourceRateHz <= 192000u &&
           (channels == 1u || channels == 2u);
}

uint64_t ExpectedFrames(const PsyX_ReferenceXA* src)
{
    if (!src || src->numerator == 0)
        return 0;
    const uint64_t quotient = src->inputFrames / src->denominator;
    const uint64_t remainder = src->inputFrames % src->denominator;
    return quotient * src->numerator +
           (remainder * src->numerator + src->denominator - 1) /
               src->denominator;
}

void EnsureRingCapacity(PsyX_ReferenceXA* src, size_t needed)
{
    if (needed <= src->ring.size())
        return;

    size_t newCap = src->ring.empty() ? 4096u : src->ring.size();
    while (newCap < needed)
        newCap <<= 1u;

    std::vector<StereoFrame> next(newCap);
    for (size_t i = 0; i < src->ringCount; ++i)
        next[i] = src->ring[(src->ringHead + i) & src->ringMask];

    src->ring.swap(next);
    src->ringMask = newCap - 1u;
    src->ringHead = 0;
}

bool Configure(PsyX_ReferenceXA* src, uint32_t sourceRateHz, uint32_t channels)
{
    if (!ValidFormat(sourceRateHz, channels))
        return false;
    if (src->sourceRateHz != 0)
        return src->sourceRateHz == sourceRateHz && src->channels == channels;

    src->sourceRateHz = sourceRateHz;
    src->channels = channels;
    if ((sourceRateHz == 37800u || sourceRateHz == 18900u) &&
        (src->outputRateHz == PSYX_REFERENCEXA_OUTPUT_RATE_HZ ||
         src->outputRateHz == PSYX_REFERENCEXA_IDEAL_OUTPUT_RATE_HZ))
    {
        src->arbitraryRate = false;
        src->taps = kTaps;
        src->firstTap = kFirstTap;
        src->denominator = 3u;
        const uint32_t baseNum = sourceRateHz == 37800u ? 14u : 28u;
        src->numerator = src->outputRateHz == PSYX_REFERENCEXA_OUTPUT_RATE_HZ
            ? (baseNum * 2u) : baseNum;
        src->coefficients = CachedCoefficients(src->numerator);
    }
    else
    {
        src->arbitraryRate = true;
        src->taps = kArbTaps;
        src->firstTap = kArbFirstTap;
        const uint32_t g = std::gcd(src->outputRateHz, sourceRateHz);
        src->numerator = src->outputRateHz / g;
        src->denominator = sourceRateHz / g;
        src->coefficients = CachedArbitraryCoefficients();
    }
    return true;
}

inline StereoFrame InputAt(const PsyX_ReferenceXA* src, int64_t index)
{
    if (index < 0 ||
        static_cast<uint64_t>(index) < src->inputBase ||
        static_cast<uint64_t>(index) >= src->inputFrames)
    {
        return { 0.0, 0.0 };
    }
    const uint64_t relative = static_cast<uint64_t>(index) - src->inputBase;
    if (relative >= src->ringCount)
        return { 0.0, 0.0 };
    return src->ring[(src->ringHead + static_cast<size_t>(relative)) & src->ringMask];
}

void DiscardOldInput(PsyX_ReferenceXA* src)
{
    const uint64_t positionNumerator =
        src->generatedFrames * src->denominator;
    const uint64_t center = positionNumerator / src->numerator;
    const int64_t firstNeeded =
        static_cast<int64_t>(center) + static_cast<int64_t>(src->firstTap);
    const uint64_t discardBefore =
        firstNeeded > 0 ? static_cast<uint64_t>(firstNeeded) : 0;
    if (discardBefore > src->inputBase && src->ringCount > 0)
    {
        const uint64_t wantDrop = discardBefore - src->inputBase;
        const size_t drop = static_cast<size_t>(
            std::min<uint64_t>(wantDrop, static_cast<uint64_t>(src->ringCount)));
        src->ringHead = (src->ringHead + drop) & src->ringMask;
        src->ringCount -= drop;
        src->inputBase += drop;
    }
}

uint64_t AvailableFrameLimit(const PsyX_ReferenceXA* src)
{
    if (src->numerator == 0)
        return 0;
    if (src->finished)
        return ExpectedFrames(src);
    const uint64_t tailSpan = static_cast<uint64_t>(src->firstTap + src->taps - 1);
    if (src->inputFrames <= tailSpan)
        return 0;

    const uint64_t usableCenters = src->inputFrames - tailSpan;
    return (usableCenters * src->numerator + src->denominator - 1) /
           src->denominator;
}

} // namespace

PsyX_ReferenceXA* PsyX_ReferenceXA_CreateForRate(uint32_t outputRateHz)
{
    if (outputRateHz != PSYX_REFERENCEXA_OUTPUT_RATE_HZ &&
        outputRateHz != PSYX_REFERENCEXA_IDEAL_OUTPUT_RATE_HZ)
    {
        return nullptr;
    }
    PsyX_ReferenceXA* src = new PsyX_ReferenceXA();
    src->outputRateHz = outputRateHz;
    return src;
}

PsyX_ReferenceXA* PsyX_ReferenceXA_Create(void)
{
    return PsyX_ReferenceXA_CreateForRate(PSYX_REFERENCEXA_OUTPUT_RATE_HZ);
}

uint32_t PsyX_ReferenceXA_OutputRate(const PsyX_ReferenceXA* src)
{
    return src ? src->outputRateHz : 0u;
}

void PsyX_ReferenceXA_Destroy(PsyX_ReferenceXA* src)
{
    delete src;
}

void PsyX_ReferenceXA_Reset(PsyX_ReferenceXA* src)
{
    if (!src)
        return;
    /* Retain ring storage capacity and outputRateHz across voice lines. */
    src->sourceRateHz = 0;
    src->channels = 0;
    src->numerator = 0;
    src->denominator = 3;
    src->taps = kTaps;
    src->firstTap = kFirstTap;
    src->arbitraryRate = false;
    src->inputFrames = 0;
    src->generatedFrames = 0;
    src->pulledFrames = 0;
    src->inputBase = 0;
    src->finished = false;
    src->coefficients = nullptr;
    src->ringHead = 0;
    src->ringCount = 0;
}

int PsyX_ReferenceXA_Push(PsyX_ReferenceXA* src,
                          const int16_t* interleaved,
                          size_t frames,
                          uint32_t sourceRateHz,
                          uint32_t channels)
{
    if (!src || !interleaved || frames == 0 || src->finished ||
        !Configure(src, sourceRateHz, channels))
    {
        return 0;
    }
    if (frames > std::numeric_limits<uint64_t>::max() - src->inputFrames)
        return 0;

    EnsureRingCapacity(src, src->ringCount + frames);
    const size_t mask = src->ringMask;
    size_t writePos = (src->ringHead + src->ringCount) & mask;
    StereoFrame* ring = src->ring.data();

    if (channels == 2)
    {
        for (size_t frame = 0; frame < frames; ++frame)
        {
            ring[writePos] = {
                static_cast<double>(interleaved[frame * 2]),
                static_cast<double>(interleaved[frame * 2 + 1])
            };
            writePos = (writePos + 1u) & mask;
        }
    }
    else
    {
        for (size_t frame = 0; frame < frames; ++frame)
        {
            const double sample = static_cast<double>(interleaved[frame]);
            ring[writePos] = { sample, sample };
            writePos = (writePos + 1u) & mask;
        }
    }
    src->ringCount += frames;
    src->inputFrames += static_cast<uint64_t>(frames);
    return 1;
}

void PsyX_ReferenceXA_Finish(PsyX_ReferenceXA* src)
{
    if (!src || src->finished)
        return;
    src->finished = true;
}

size_t PsyX_ReferenceXA_PullStereo(PsyX_ReferenceXA* src,
                                   double* interleavedStereo,
                                   size_t maxFrames)
{
    if (!src || !interleavedStereo || maxFrames == 0 || src->numerator == 0)
        return 0;

    const uint64_t limit = AvailableFrameLimit(src);
    const size_t ringCap = src->ring.size();
    const size_t ringMask = src->ringMask;
    const StereoFrame* ring = src->ring.data();
    size_t produced = 0;

    const int taps = src->taps;
    const int firstTap = src->firstTap;
    const bool arbitraryRate = src->arbitraryRate;

    while (produced < maxFrames && src->generatedFrames < limit)
    {
        const uint64_t positionNumerator =
            src->generatedFrames * src->denominator;
        const uint64_t center = positionNumerator / src->numerator;
        const uint64_t rem = positionNumerator % src->numerator;
        const uint32_t phase = arbitraryRate
            ? static_cast<uint32_t>((rem * kArbPhases) / src->numerator)
            : static_cast<uint32_t>(rem);
        const int64_t firstIndex = static_cast<int64_t>(center) + firstTap;
        const int64_t lastNeeded = firstIndex + taps - 1;
        if (!src->finished &&
            lastNeeded >= static_cast<int64_t>(src->inputFrames))
        {
            break;
        }

        const double* coeffs = src->coefficients + static_cast<size_t>(phase) * taps;
        double accL = 0.0;
        double accR = 0.0;

        if (firstIndex >= static_cast<int64_t>(src->inputBase) &&
            lastNeeded < static_cast<int64_t>(src->inputFrames))
        {
            const size_t rel = static_cast<size_t>(
                static_cast<uint64_t>(firstIndex) - src->inputBase);
            if (rel + static_cast<size_t>(taps) <= src->ringCount)
            {
                const size_t start = (src->ringHead + rel) & ringMask;
                if (start + static_cast<size_t>(taps) <= ringCap)
                {
                    /* Contiguous fast path: single flat pointer loop. */
                    const StereoFrame* p = ring + start;
                    for (int tap = 0; tap < taps; ++tap)
                    {
                        const double c = coeffs[tap];
                        accL += p[tap].left * c;
                        accR += p[tap].right * c;
                    }
                }
                else
                {
                    const size_t firstPart = ringCap - start;
                    const StereoFrame* p0 = ring + start;
                    for (size_t tap = 0; tap < firstPart; ++tap)
                    {
                        const double c = coeffs[tap];
                        accL += p0[tap].left * c;
                        accR += p0[tap].right * c;
                    }
                    const StereoFrame* p1 = ring;
                    for (size_t tap = firstPart; tap < static_cast<size_t>(taps); ++tap)
                    {
                        const double c = coeffs[tap];
                        accL += p1[tap - firstPart].left * c;
                        accR += p1[tap - firstPart].right * c;
                    }
                }
            }
            else
            {
                for (int tap = 0; tap < taps; ++tap)
                {
                    const StereoFrame s = InputAt(src, firstIndex + tap);
                    const double c = coeffs[tap];
                    accL += s.left * c;
                    accR += s.right * c;
                }
            }
        }
        else
        {
            for (int tap = 0; tap < taps; ++tap)
            {
                const StereoFrame s = InputAt(src, firstIndex + tap);
                const double c = coeffs[tap];
                accL += s.left * c;
                accR += s.right * c;
            }
        }

        interleavedStereo[produced * 2] = accL;
        interleavedStereo[produced * 2 + 1] = accR;
        ++produced;
        ++src->generatedFrames;
        ++src->pulledFrames;
    }

    DiscardOldInput(src);
    return produced;
}

size_t PsyX_ReferenceXA_QueuedFrames(const PsyX_ReferenceXA* src)
{
    if (!src)
        return 0;
    const uint64_t limit = AvailableFrameLimit(src);
    const uint64_t queued =
        limit > src->pulledFrames ? limit - src->pulledFrames : 0;
    return static_cast<size_t>(std::min<uint64_t>(
        queued, std::numeric_limits<size_t>::max()));
}

uint64_t PsyX_ReferenceXA_InputFrames(const PsyX_ReferenceXA* src)
{
    return src ? src->inputFrames : 0;
}

uint64_t PsyX_ReferenceXA_OutputFrames(const PsyX_ReferenceXA* src)
{
    return src ? src->generatedFrames : 0;
}

uint64_t PsyX_ReferenceXA_ExpectedOutputFrames(const PsyX_ReferenceXA* src)
{
    return ExpectedFrames(src);
}

int PsyX_ReferenceXA_IsFinished(const PsyX_ReferenceXA* src)
{
    return src && src->finished ? 1 : 0;
}

int PsyX_ReferenceXA_IsDrained(const PsyX_ReferenceXA* src)
{
    return src && src->finished &&
           src->pulledFrames == ExpectedFrames(src) ? 1 : 0;
}
