//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     synthetic_backend.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    synthetic:// : a seeded auditory-oddball EEG/MEG session.
 *
 * Every sample is a pure function of the seed, the sample index and the channel, so a recording does not
 * depend on block size, pacing or restarts. Signal per channel c (1 model unit = 1 uV on EEG, 20 fT on MEG):
 *
 *     x_c(s) = noise * 10 * N(0, 1) + 8 * sin(2 pi alpha t + d(t) + phi_c) + evoked * w_c * sum_k erp_k(s)
 *
 * with t = s / sfreq and d(t) a smooth phase drift (cosine-interpolated random values every 0.5 s, within
 * +-1.5 pi), so the rhythm is not phase-locked to the stimuli, as in real recordings. w_c = cos(pi c / n) (a dipolar topography over the n channels of one kind). Trial k starts at
 * (k + 1 + 0.1 u_k) * interval seconds; it is a target with probability targets, a standard otherwise.
 * Standards evoke an N100 (-5 at 100 ms, sigma 25 ms) and a P200 (+4 at 200 ms, sigma 40 ms); targets add
 * a P300 (+8 at 350 ms, sigma 80 ms). The stim channel holds the trial code (1 standard, 2 target) for 5 ms.
 *
 * Further modalities are separate streams at their own rates, like the separate amplifiers of a multimodal
 * session, all on one clock domain so their samples map onto each other exactly (rates must then be whole Hz;
 * the domain tick is their least common multiple). Each stream carries the trial events at the first of its
 * samples at or after the onset. Per stimulus (flash and tone of a visual-auditory oddball):
 * - fnirs: source-detector pairs with HbO and HbR (M): canonical haemodynamic response (peak 5 s, undershoot
 *   15 s, HbR -0.3 x HbO), Mayer waves (0.1 Hz), respiration (0.25 Hz), cardiac pulsation (1 Hz).
 * - ecog (V): the ERP at 4x the EEG amplitude plus a high-gamma burst (80-140 Hz, 150 ms after onset) on a focal
 *   group of contacts.
 * - erg (V): the flash ERG: a-wave (-80 uV at 15 ms), b-wave (+160 uV at 40 ms), oscillatory potentials
 *   (120 Hz around 30 ms).
 * - fnirs, further: short-separation channels (8 mm, fnirs_short) that see the systemic physiology but not the cortex,
 *   the cardiac pulsation at heart_rate, motion artefacts (fnirs_motion per minute: spikes of 0.25 s and baseline
 *   shifts that decay over 15 s, on every channel), and the optode positions on a head of 9 cm radius (channel
 *   location: midpoint, source, detector; long channels 30 mm apart).
 * - fus (functional ultrasound): power-Doppler frames of fus x fus_depth pixels of 0.1 mm (geometry ImageFrame): a
 *   seeded vessel tree with multiplicative speckle, the cerebral blood volume of a task region rising by 25 % with a
 *   haemodynamic response that peaks after 3 s.
 * With design=blocks, fNIRS and fUS answer blocks of a task (task_block seconds of rest, then of task, alternating), marked
 * by events with code 3 ("task") on their streams, instead of the trials.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../detail/synthetic_backend.h"
#include "../detail/device_uri_params.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <numeric>
#include <thread>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::detail;

namespace
{

using Clock = std::chrono::steady_clock;

#if defined(_WIN32) && defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
/** Pace short synthetic blocks without changing the system timer resolution or spinning between blocks. */
class WindowsBlockTimer
{
public:
    void start()
    {
        m_stop.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        m_timer.reset(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE));
    }

    void stop() const
    {
        if (m_stop) {
            SetEvent(m_stop.get());
        }
    }

    /** @return True on deadline or stop. On failure the caller waits on its condition variable. */
    bool wait_until(Clock::time_point deadline) const
    {
        if (!m_timer || !m_stop) {
            return false;
        }
        const HANDLE handles[]{m_stop.get(), m_timer.get()};
        using Tick = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;
        const auto remaining = std::chrono::ceil<Tick>(deadline - Clock::now());
        if (remaining <= Tick::zero()) {
            return true;
        }
        LARGE_INTEGER due{};
        due.QuadPart = -remaining.count(); // negative for a relative interval in 100 ns units
        if (!SetWaitableTimer(m_timer.get(), &due, 0, nullptr, nullptr, FALSE)) {
            return false;
        }
        const DWORD result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        return result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0 + 1;
    }

private:
    struct Close
    {
        void operator()(HANDLE handle) const noexcept
        {
            CloseHandle(handle);
        }
    };
    std::unique_ptr<void, Close> m_timer;
    std::unique_ptr<void, Close> m_stop;
};
#endif

constexpr double kPi = 3.14159265358979323846;
constexpr double kEegUnit = 1e-6;   // V per model unit
constexpr double kMegUnit = 20e-15; // T per model unit
constexpr double kNoiseRms = 10.0;
constexpr double kAlphaAmplitude = 8.0;
constexpr double kDriftKnotSeconds = 0.5;
constexpr double kDriftRange = 1.5 * 3.14159265358979323846;
constexpr double kWindowSeconds = 0.8; // evoked responses have decayed below 1e-4 of their peak by then
constexpr double kJitter = 0.1;
constexpr double kPulseSeconds = 0.005;
constexpr std::int32_t kStandard = 1;
constexpr std::int32_t kTarget = 2;

struct Component
{
    double amplitude;
    double latency;
    double width;

    [[nodiscard]] double at(double t) const noexcept
    {
        const double z = (t - latency) / width;
        return amplitude * std::exp(-0.5 * z * z);
    }
};

constexpr Component kN100{-5.0, 0.100, 0.025};
constexpr Component kP200{4.0, 0.200, 0.040};
constexpr Component kP300{8.0, 0.350, 0.080};

enum Stream : std::uint64_t
{
    NoiseStream = 1,
    PhaseStream = 2,
    TrialStream = 3,
    JitterStream = 4,
    DriftStream = 5,
    FnirsNoiseStream = 6,
    EcogNoiseStream = 7,
    ErgNoiseStream = 8,
    ModalityPhaseStream = 9,
    ImpedanceStream = 10,
    MotionStream = 11,
    FusNoiseStream = 12,
    VesselStream = 13
};

constexpr double kFnirsUnit = 1e-6; // M per model unit (1 uM)
constexpr double kFnirsWindowSeconds = 32.0;
constexpr double kEcogWindowSeconds = 0.8;
constexpr double kErgWindowSeconds = 0.25;
constexpr double kHighGammaHz[3] = {80.0, 110.0, 140.0};
constexpr double kOscillatoryPotentialHz = 120.0;

constexpr Component kAWave{-80.0, 0.015, 0.005};
constexpr Component kBWave{160.0, 0.040, 0.012};
constexpr Component kHighGamma{6.0, 0.150, 0.050};
constexpr double kHeadRadius = 0.09;       // m
constexpr double kLongSeparation = 0.030;  // m between source and detector of a long channel
constexpr double kShortSeparation = 0.008; // m of a short-separation channel
constexpr double kFusPixel = 0.1;          // mm
constexpr double kFusSpeedup = 5.0 / 3.0;  // the CBV response of fUS peaks after 3 s, the HRF after 5 s
constexpr std::int32_t kTask = 3;          // event code of a task block

constexpr std::uint64_t mix(std::uint64_t x) noexcept
{
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

constexpr std::uint64_t hash(std::uint64_t seed, Stream stream, std::uint64_t a, std::uint64_t b = 0) noexcept
{
    return mix(mix(mix(seed ^ (stream * 0xD6E8FEB86659FD93ULL)) ^ a) ^ b);
}

double uniform(std::uint64_t h) noexcept
{
    return static_cast<double>(h >> 11U) * 0x1.0p-53;
}

/** Two independent standard normal values from one hash (Box-Muller). */
std::array<double, 2> gaussianPair(std::uint64_t h) noexcept
{
    const double u1 = (static_cast<double>(h >> 32U) + 0.5) * 0x1.0p-32;
    const double u2 = (static_cast<double>(h & 0xFFFFFFFFULL) + 0.5) * 0x1.0p-32;
    const double r = std::sqrt(-2.0 * std::log(u1));
    return {r * std::cos(2.0 * kPi * u2), r * std::sin(2.0 * kPi * u2)};
}

/** Canonical double-gamma haemodynamic response (SPM), 1 at its peak. */
class Hrf
{
public:
    Hrf()
    {
        for (int i = 1; i < 3200; ++i) {
            m_peak = std::max(m_peak, raw(0.01 * i));
        }
    }

    [[nodiscard]] double at(double t) const noexcept
    {
        return t <= 0.0 ? 0.0 : raw(t) / m_peak;
    }

    /** @return The response to a block that started @p t seconds ago and lasts, normalized to a plateau of 1. */
    [[nodiscard]] double step(double t) const
    {
        if (t <= 0.0) {
            return 0.0;
        }
        if (m_integral.empty()) {
            m_integral.reserve(kTable + 1);
            double sum = 0.0;
            m_integral.push_back(0.0);
            for (std::size_t i = 1; i <= kTable; ++i) {
                sum += 0.5 * (at(static_cast<double>(i - 1) * kTableStep) + at(static_cast<double>(i) * kTableStep)) * kTableStep;
                m_integral.push_back(sum);
            }
        }
        const double position = t / kTableStep;
        if (position >= static_cast<double>(kTable)) {
            return 1.0;
        }
        const auto i = static_cast<std::size_t>(position);
        const double w = position - static_cast<double>(i);
        return ((1.0 - w) * m_integral[i] + w * m_integral[i + 1]) / m_integral.back();
    }

private:
    static constexpr std::size_t kTable = 3200; // 32 s
    static constexpr double kTableStep = 0.01;  // s
    mutable std::vector<double> m_integral;
    static double raw(double t) noexcept
    {
        constexpr double kGamma6 = 120.0;
        constexpr double kGamma16 = 1307674368000.0;
        return std::pow(t, 5.0) * std::exp(-t) / kGamma6 - std::pow(t, 15.0) * std::exp(-t) / (6.0 * kGamma16);
    }

    double m_peak = 0.0;
};

enum class Modality : std::uint8_t
{
    Fnirs,
    Ecog,
    Erg,
    Fus
};

//=============================================================================================================

struct Config
{
    std::size_t eeg = 8;
    std::size_t meg = 0;
    bool stim = true;
    double sfreq = 1000.0;
    std::size_t block = 0;
    bool realtime = true;
    double speed = 1.0;
    std::uint64_t totalSamples = 0;
    std::uint64_t seed = 0;
    double noise = 1.0;
    double alpha = 10.0;
    double interval = 1.0;
    double targets = 0.2;
    double evoked = 1.0;
    std::uint64_t pulse = 1;
    std::size_t fnirs = 0;      // source-detector pairs, two channels (HbO, HbR) each
    std::size_t fnirsShort = 0; // short-separation pairs
    bool blocks = false;        // design=blocks: fNIRS and fUS answer task blocks, not trials
    double taskBlock = 20.0;    // s of a task block (design=blocks)
    double heartRate = 60.0;    // beats per minute
    double fnirsMotion = 0.0;   // motion artefacts per minute
    std::size_t fus = 0;        // fUS pixels across
    std::size_t fusDepth = 0;   // fUS pixels in depth
    double fusSfreq = 5.0;
    std::size_t ecog = 0;
    std::size_t erg = 0;
    double fnirsSfreq = 10.0;
    double ecogSfreq = 2000.0;
    double ergSfreq = 2000.0;
    bool triggerOut = false;          // output stream "trigger_out", recorded back in "trigger_out_capture"
    std::uint64_t ticksPerSecond = 0; // shared clock domain; 0 = the EEG/MEG rate is not a whole number of Hz
    ThreadPolicy thread;              // placement and priority of the producer thread
};

bool wholeHz(double rate) noexcept
{
    return rate >= 1.0 && rate == std::round(rate);
}

StreamError invalid(std::string what)
{
    return {StreamErrorCode::InvalidParameter, std::move(what)};
}

StreamExpected<Config> parseConfig(const DeviceURI& uri)
{
    Config c;
    if (!uri.target.empty()) {
        return invalid("target '" + uri.target + "': synthetic:// takes no target, only parameters");
    }
    const auto eeg = paramInt(uri, "eeg", 8, 0, 4096);
    const auto meg = paramInt(uri, "meg", 0, 0, 4096);
    const auto stim = paramBool(uri, "stim", true);
    const auto sfreq = paramDouble(uri, "sfreq", 1000.0, 0.001, 1e6);
    const auto block = paramInt(uri, "block", 0, 1, 1 << 20);
    const auto realtime = paramBool(uri, "realtime", true);
    const auto speed = paramDouble(uri, "speed", 1.0, 0.01, 1e4);
    const auto duration = paramDouble(uri, "duration", 0.0, 0.0, 1e7);
    const auto seed = paramInt(uri, "seed", 0, 0, INT64_MAX);
    const auto noise = paramDouble(uri, "noise", 1.0, 0.0, 1e3);
    const auto alpha = paramDouble(uri, "alpha", 10.0, 0.0, 5e5);
    const auto interval = paramDouble(uri, "interval", 1.0, 0.0, 3600.0);
    const auto targets = paramDouble(uri, "targets", 0.2, 0.0, 1.0);
    const auto evoked = paramDouble(uri, "evoked", 1.0, 0.0, 1e3);
    const auto fnirs = paramInt(uri, "fnirs", 0, 0, 1024);
    const auto ecog = paramInt(uri, "ecog", 0, 0, 4096);
    const auto erg = paramInt(uri, "erg", 0, 0, 64);
    const auto fnirsSfreq = paramDouble(uri, "fnirs_sfreq", 10.0, 3.0, 1e3);
    const auto ecogSfreq = paramDouble(uri, "ecog_sfreq", 2000.0, 300.0, 1e6);
    const auto ergSfreq = paramDouble(uri, "erg_sfreq", 2000.0, 300.0, 1e6);
    const auto triggerOut = paramBool(uri, "trigger_out", false);
    const auto fnirsShort = paramInt(uri, "fnirs_short", 0, 0, 1024);
    const auto taskBlock = paramDouble(uri, "task_block", 20.0, 1.0, 600.0);
    const auto heartRate = paramDouble(uri, "heart_rate", 60.0, 30.0, 240.0);
    const auto fnirsMotion = paramDouble(uri, "fnirs_motion", 0.0, 0.0, 60.0);
    const auto fus = paramInt(uri, "fus", 0, 0, 256);
    const auto fusDepth = paramInt(uri, "fus_depth", 0, 0, 256);
    const auto fusSfreq = paramDouble(uri, "fus_sfreq", 5.0, 1.0, 50.0);
    const std::string_view design = uri.param("design").value_or("events");
    if (design != "events" && design != "blocks") {
        return invalid("design=" + std::string(design) + ": events or blocks");
    }
    auto thread = paramThreadPolicy(uri);
    for (const StreamError& error :
         {eeg.error(), meg.error(), stim.error(), sfreq.error(), block.error(), realtime.error(), speed.error(),
          duration.error(), seed.error(), noise.error(), alpha.error(), interval.error(), targets.error(),
          evoked.error(), fnirs.error(), ecog.error(), erg.error(), fnirsSfreq.error(), ecogSfreq.error(),
          ergSfreq.error(), triggerOut.error(), fnirsShort.error(), taskBlock.error(), heartRate.error(), fnirsMotion.error(), fus.error(),
          fusDepth.error(), fusSfreq.error(), thread.error()}) {
        if (!error.ok()) {
            return error;
        }
    }
    c.thread = std::move(*thread);
    c.fnirs = static_cast<std::size_t>(*fnirs);
    c.fnirsShort = static_cast<std::size_t>(*fnirsShort);
    c.blocks = design == "blocks";
    c.taskBlock = *taskBlock;
    c.heartRate = *heartRate;
    c.fnirsMotion = *fnirsMotion;
    c.fus = static_cast<std::size_t>(*fus);
    c.fusDepth = *fusDepth > 0 ? static_cast<std::size_t>(*fusDepth) : c.fus;
    c.fusSfreq = *fusSfreq;
    c.ecog = static_cast<std::size_t>(*ecog);
    c.erg = static_cast<std::size_t>(*erg);
    c.fnirsSfreq = *fnirsSfreq;
    c.ecogSfreq = *ecogSfreq;
    c.ergSfreq = *ergSfreq;
    c.eeg = static_cast<std::size_t>(*eeg);
    c.meg = static_cast<std::size_t>(*meg);
    c.stim = *stim;
    c.triggerOut = *triggerOut;
    c.sfreq = *sfreq;
    c.block = *block > 0 ? static_cast<std::size_t>(*block) : static_cast<std::size_t>(std::max(1.0, std::round(c.sfreq / 100.0)));
    c.realtime = *realtime;
    c.speed = *speed;
    c.totalSamples = static_cast<std::uint64_t>(std::llround(*duration * c.sfreq));
    c.seed = static_cast<std::uint64_t>(*seed);
    c.noise = *noise;
    c.alpha = *alpha;
    c.interval = *interval;
    c.targets = *targets;
    c.evoked = *evoked;
    c.pulse = static_cast<std::uint64_t>(std::max(1.0, std::ceil(kPulseSeconds * c.sfreq - 1e-9)));

    if (c.fnirs + c.fnirsShort > 0 && c.fnirsSfreq <= 2.0 * c.heartRate / 60.0) {
        return invalid("fnirs_sfreq=" + std::to_string(c.fnirsSfreq) + " must lie above twice the heart rate of " + std::to_string(c.heartRate / 60.0) + " Hz");
    }
    if (c.eeg + c.meg == 0 && !c.stim) {
        return invalid("eeg=0, meg=0 and stim=0 leave synthetic:// without channels");
    }
    if (c.alpha >= c.sfreq / 2.0) {
        return invalid("alpha=" + std::to_string(c.alpha) + " must stay below the Nyquist frequency sfreq/2");
    }
    if (c.interval > 0.0 && c.interval * c.sfreq < 2.0 * static_cast<double>(c.pulse)) {
        return invalid("interval=" + std::to_string(c.interval) + " is shorter than two 5 ms trigger pulses");
    }
    // One clock domain: every rate a whole number of Hz, the domain tick their least common multiple.
    const std::pair<const char*, double> rates[] = {{"sfreq", c.sfreq},
                                                    {"fnirs_sfreq", c.fnirs + c.fnirsShort > 0 ? c.fnirsSfreq : 0.0},
                                                    {"ecog_sfreq", c.ecog > 0 ? c.ecogSfreq : 0.0},
                                                    {"erg_sfreq", c.erg > 0 ? c.ergSfreq : 0.0},
                                                    {"fus_sfreq", c.fus > 0 ? c.fusSfreq : 0.0}};
    const bool extra = c.fnirs + c.fnirsShort + c.ecog + c.erg + c.fus > 0;
    std::uint64_t ticks = 1;
    for (const auto& [name, rate] : rates) {
        if (rate == 0.0) {
            continue;
        }
        if (!wholeHz(rate)) {
            if (extra) {
                return invalid(std::string(name) + "=" + std::to_string(rate) +
                               " must be a whole number of Hz for the streams to share the device clock");
            }
            return c; // a single stream at a fractional rate: no exact clock domain
        }
        ticks = std::lcm(ticks, static_cast<std::uint64_t>(rate));
    }
    c.ticksPerSecond = ticks;
    return c;
}

//=============================================================================================================

struct Trial
{
    std::uint64_t onset = 0;
    std::int32_t code = 0;
};

/** The signal model; stateless after construction, so any sample can be computed in any order. */
class Model
{
public:
    explicit Model(const Config& config)
    : m_c(config)
    , m_analog(config.eeg + config.meg)
    , m_window(static_cast<std::uint64_t>(std::ceil(kWindowSeconds * config.sfreq)))
    {
        for (std::size_t c = 0; c < m_analog; ++c) {
            const bool eeg = c < m_c.eeg;
            const std::size_t index = eeg ? c : c - m_c.eeg;
            const std::size_t count = eeg ? m_c.eeg : m_c.meg;
            m_weight.push_back(std::cos(kPi * static_cast<double>(index) / static_cast<double>(count)));
            m_phase.push_back(2.0 * kPi * uniform(hash(m_c.seed, PhaseStream, c)));
            m_unit.push_back(eeg ? kEegUnit : kMegUnit);
        }
    }

    [[nodiscard]] std::size_t channels() const noexcept
    {
        return m_analog + (m_c.stim ? 1U : 0U);
    }

    [[nodiscard]] Trial trial(std::uint64_t k) const noexcept
    {
        const double start = static_cast<double>(k + 1) + kJitter * uniform(hash(m_c.seed, JitterStream, k));
        Trial t;
        t.onset = static_cast<std::uint64_t>(std::llround(start * m_c.interval * m_c.sfreq));
        t.code = uniform(hash(m_c.seed, TrialStream, k)) < m_c.targets ? kTarget : kStandard;
        return t;
    }

    /** @return Upper bound of the trials whose responses of @p window samples touch a block of n samples. */
    [[nodiscard]] std::size_t maxTrials(std::size_t n, std::uint64_t window) const noexcept
    {
        if (m_c.interval <= 0.0) {
            return 0;
        }
        return static_cast<std::size_t>(static_cast<double>(n + window) / (m_c.interval * m_c.sfreq)) + 4;
    }

    [[nodiscard]] std::size_t maxTrials(std::size_t n) const noexcept
    {
        return maxTrials(n, m_window);
    }

    /**
     * Collects the trials whose response of @p window samples or trigger overlaps samples [first, last].
     * Allocation-free within maxTrials.
     */
    void trials(std::uint64_t first, std::uint64_t last, std::uint64_t window, std::vector<Trial>& out) const
    {
        out.clear();
        if (m_c.interval <= 0.0) {
            return;
        }
        const double perTrial = m_c.interval * m_c.sfreq;
        const std::uint64_t low = first > window ? first - window : 0;
        const double kLow = std::floor(static_cast<double>(low) / perTrial) - 2.0;
        const auto kMin = static_cast<std::uint64_t>(std::max(0.0, kLow));
        const auto kMax = static_cast<std::uint64_t>(static_cast<double>(last) / perTrial);
        for (std::uint64_t k = kMin; k <= kMax; ++k) {
            const Trial t = trial(k);
            if (t.onset <= last && t.onset + window > first) {
                out.push_back(t);
            }
        }
    }

    void trials(std::uint64_t first, std::uint64_t last, std::vector<Trial>& out) const
    {
        trials(first, last, m_window, out);
    }

    /** @return The phase drift of the rhythm at t seconds. */
    [[nodiscard]] double drift(double t) const noexcept
    {
        const double knot = t / kDriftKnotSeconds;
        const double k = std::floor(knot);
        const double w = 0.5 - 0.5 * std::cos(kPi * (knot - k));
        const auto index = static_cast<std::uint64_t>(k);
        const double a = 2.0 * uniform(hash(m_c.seed, DriftStream, index)) - 1.0;
        const double b = 2.0 * uniform(hash(m_c.seed, DriftStream, index + 1)) - 1.0;
        return kDriftRange * (a + (b - a) * w);
    }

    /** Writes the frame of sample s (all channels, physical units) to out. */
    void frame(std::uint64_t s, const std::vector<Trial>& trials, float* out) const noexcept
    {
        double erp = 0.0;
        float trigger = 0.0F;
        for (const Trial& t : trials) {
            if (s < t.onset || s - t.onset >= m_window) {
                continue;
            }
            const double latency = static_cast<double>(s - t.onset) / m_c.sfreq;
            erp += kN100.at(latency) + kP200.at(latency) + (t.code == kTarget ? kP300.at(latency) : 0.0);
            if (s - t.onset < m_c.pulse) {
                trigger = static_cast<float>(t.code);
            }
        }
        erp *= m_c.evoked;

        const double cycles = m_c.alpha * static_cast<double>(s) / m_c.sfreq;
        const double alphaPhase = 2.0 * kPi * (cycles - std::floor(cycles)) + drift(static_cast<double>(s) / m_c.sfreq);
        for (std::size_t c = 0; c < m_analog; c += 2) {
            double z[2] = {0.0, 0.0};
            if (m_c.noise > 0.0) {
                const std::uint64_t h = hash(m_c.seed, NoiseStream, s, c / 2);
                const double u1 = (static_cast<double>(h >> 32U) + 0.5) * 0x1.0p-32;
                const double u2 = (static_cast<double>(h & 0xFFFFFFFFULL) + 0.5) * 0x1.0p-32;
                const double r = std::sqrt(-2.0 * std::log(u1));
                z[0] = r * std::cos(2.0 * kPi * u2);
                z[1] = r * std::sin(2.0 * kPi * u2);
            }
            for (std::size_t j = 0; j < 2 && c + j < m_analog; ++j) {
                const std::size_t ch = c + j;
                double v = m_c.noise * kNoiseRms * z[j] + m_weight[ch] * erp;
                if (m_c.alpha > 0.0) {
                    v += kAlphaAmplitude * std::sin(alphaPhase + m_phase[ch]);
                }
                out[ch] = static_cast<float>(v * m_unit[ch]);
            }
        }
        if (m_c.stim) {
            out[m_analog] = trigger;
        }
    }

private:
    Config m_c;
    std::size_t m_analog;
    std::uint64_t m_window;
    std::vector<double> m_weight;
    std::vector<double> m_phase;
    std::vector<double> m_unit;
};

//=============================================================================================================

/** @return The rate of a further modality. */
double modality_rate(const Config& config, Modality modality) noexcept
{
    switch (modality) {
        case Modality::Fnirs:
            return config.fnirsSfreq;
        case Modality::Ecog:
            return config.ecogSfreq;
        case Modality::Erg:
            return config.ergSfreq;
        case Modality::Fus:
            return config.fusSfreq;
    }
    return config.sfreq;
}

/** @return The units of a further modality: long fNIRS pairs, contacts, electrodes or fUS pixels. */
std::size_t modality_count(const Config& config, Modality modality) noexcept
{
    switch (modality) {
        case Modality::Fnirs:
            return config.fnirs;
        case Modality::Ecog:
            return config.ecog;
        case Modality::Erg:
            return config.erg;
        case Modality::Fus:
            return config.fus * config.fusDepth;
    }
    return 0;
}

/** @return The point at polar angle @p theta and azimuth @p phi on the head, in metres (x right, y anterior, z up). */
std::array<double, 3> on_head(double theta, double phi) noexcept
{
    return {kHeadRadius * std::sin(theta) * std::cos(phi), kHeadRadius * std::sin(theta) * std::sin(phi), kHeadRadius * std::cos(theta)};
}

/**
 * A further modality at its own rate, sampled on the clock domain of the EEG/MEG stream: stream sample s lies at
 * domain tick s * ticksPerSample, EEG/MEG sample k (and so a trial onset) at k * baseTicksPerSample.
 */
class ModalityModel
{
public:
    ModalityModel(const Config& config, Modality modality)
    : m_c(config)
    , m_modality(modality)
    , m_sfreq(modality_rate(config, modality))
    , m_ticksPerSample(config.ticksPerSecond / static_cast<std::uint64_t>(m_sfreq))
    , m_baseTicksPerSample(config.ticksPerSecond / static_cast<std::uint64_t>(config.sfreq))
    , m_count(modality_count(config, modality))
    , m_short(modality == Modality::Fnirs ? config.fnirsShort : 0)
    {
        const bool haemodynamic = modality == Modality::Fnirs || modality == Modality::Fus;
        const double window = haemodynamic ? kFnirsWindowSeconds : (modality == Modality::Ecog ? kEcogWindowSeconds : kErgWindowSeconds);
        m_window = static_cast<std::uint64_t>(std::ceil(window * config.sfreq)) + 1;
        m_pulse = static_cast<std::uint64_t>(std::max(1.0, std::ceil(kPulseSeconds * m_sfreq - 1e-9)));
        const auto base = static_cast<std::uint64_t>(modality) * 100000;
        for (std::size_t c = 0; c < 4 * m_count + 3; ++c) {
            m_phase.push_back(2.0 * kPi * uniform(hash(m_c.seed, ModalityPhaseStream, base + c)));
        }
        for (std::size_t c = 0; c < m_count; ++c) {
            const double x = static_cast<double>(c) / static_cast<double>(m_count);
            m_weight.push_back(modality == Modality::Erg ? 0.9 + 0.2 * uniform(hash(m_c.seed, ModalityPhaseStream, base + 50000 + c))
                                                         : std::cos(kPi * x));
            const double focus = (x - 0.3) / (0.1 + 1.0 / static_cast<double>(m_count));
            m_focal.push_back(std::exp(-0.5 * focus * focus));
        }
        if (haemodynamic) {
            static_cast<void>(m_hrf.step(1.0)); // the table of the block response, before the producer thread runs
        }
        if (modality == Modality::Fnirs) {
            layout_optodes();
        } else if (modality == Modality::Fus) {
            draw_vessels();
        }
    }

    /** @return Where the optodes of pair @p i are (long pairs first, then the short ones). */
    [[nodiscard]] const StreamChannelLocation& location(std::size_t i) const noexcept
    {
        return m_locations[i];
    }

    /** @return The source and detector numbers of pair @p i, from 1. */
    [[nodiscard]] std::pair<std::size_t, std::size_t> optodes(std::size_t i) const noexcept
    {
        if (i < m_count) {
            return {i + 1, i + 1};
        }
        const std::size_t j = i - m_count;
        return {m_count > 0 ? j % m_count + 1 : j + 1, m_count + j + 1};
    }

    /** @return Short-separation pairs. */
    [[nodiscard]] std::size_t short_pairs() const noexcept
    {
        return m_short;
    }

    /** @return The first sample of this stream at or after @p seconds. */
    [[nodiscard]] std::uint64_t sampleAtOrAfterTime(double seconds) const noexcept
    {
        return static_cast<std::uint64_t>(std::ceil(seconds * m_sfreq - 1e-9));
    }

    [[nodiscard]] Modality modality() const noexcept
    {
        return m_modality;
    }

    [[nodiscard]] double sfreq() const noexcept
    {
        return m_sfreq;
    }

    [[nodiscard]] std::uint64_t ticksPerSample() const noexcept
    {
        return m_ticksPerSample;
    }

    [[nodiscard]] std::size_t channels() const noexcept
    {
        return m_modality == Modality::Fnirs ? 2 * (m_count + m_short) : m_count;
    }

    /** @return Response length in EEG/MEG samples, for Model::trials(). */
    [[nodiscard]] std::uint64_t window() const noexcept
    {
        return m_window;
    }

    [[nodiscard]] std::uint64_t pulse() const noexcept
    {
        return m_pulse;
    }

    /** @return The first sample of this stream at or after EEG/MEG sample @p onset. */
    [[nodiscard]] std::uint64_t sampleAtOrAfter(std::uint64_t onset) const noexcept
    {
        return (onset * m_baseTicksPerSample + m_ticksPerSample - 1) / m_ticksPerSample;
    }

    /** @return The EEG/MEG samples [first, last] spanned by samples [from, to] of this stream. */
    [[nodiscard]] std::pair<std::uint64_t, std::uint64_t> baseRange(std::uint64_t from, std::uint64_t to) const noexcept
    {
        return {from * m_ticksPerSample / m_baseTicksPerSample,
                (to * m_ticksPerSample + m_baseTicksPerSample - 1) / m_baseTicksPerSample};
    }

    /** Writes the frame of sample @p s (all channels, physical units) to @p out. */
    void frame(std::uint64_t s, const std::vector<Trial>& trials, float* out) const noexcept
    {
        const auto tick = static_cast<std::int64_t>(s * m_ticksPerSample);
        const double t = static_cast<double>(tick) / static_cast<double>(m_c.ticksPerSecond);
        double slow = 0.0; // ERP (ECoG), haemodynamic response (fNIRS), flash ERG
        double fast = 0.0; // high-gamma envelope (ECoG)
        for (const Trial& trial : trials) {
            const std::int64_t delta = tick - static_cast<std::int64_t>(trial.onset * m_baseTicksPerSample);
            const double latency = static_cast<double>(delta) / static_cast<double>(m_c.ticksPerSecond);
            if (latency < 0.0) {
                continue;
            }
            const double gain = trial.code == kTarget ? 1.5 : 1.0;
            switch (m_modality) {
                case Modality::Fnirs:
                    slow += latency < kFnirsWindowSeconds ? gain * m_hrf.at(latency) : 0.0;
                    break;
                case Modality::Ecog:
                    if (latency < kEcogWindowSeconds) {
                        slow += kN100.at(latency) + kP200.at(latency) + (trial.code == kTarget ? kP300.at(latency) : 0.0);
                        fast += gain * kHighGamma.at(latency);
                    }
                    break;
                case Modality::Erg:
                    if (latency < kErgWindowSeconds) {
                        const double op = (latency - 0.030) / 0.008;
                        slow += kAWave.at(latency) + kBWave.at(latency) +
                            12.0 * std::sin(2.0 * kPi * kOscillatoryPotentialHz * latency) * std::exp(-0.5 * op * op);
                    }
                    break;
                case Modality::Fus:
                    slow += latency < kFnirsWindowSeconds ? gain * m_hrf.at(latency * kFusSpeedup) : 0.0;
                    break;
            }
        }
        if (m_c.blocks && (m_modality == Modality::Fnirs || m_modality == Modality::Fus)) {
            slow = block_response(t, m_modality == Modality::Fus ? kFusSpeedup : 1.0);
        }
        slow *= m_c.evoked;
        fast *= m_c.evoked;
        if (m_modality == Modality::Fus) {
            for (std::size_t p = 0; p < m_count; p += 2) {
                const auto z = m_c.noise > 0.0 ? gaussianPair(hash(m_c.seed, FusNoiseStream, s, p / 2)) : std::array<double, 2>{};
                for (std::size_t j = 0; j < 2 && p + j < m_count; ++j) {
                    const std::size_t px = p + j;
                    out[px] = static_cast<float>(m_baseline[px] * (1.0 + 0.25 * m_region[px] * slow) * (1.0 + m_c.noise * 0.05 * z[j]));
                }
            }
            return;
        }

        if (m_modality == Modality::Fnirs) {
            const std::size_t g = 4 * m_count;
            const double mayer = m_c.noise * 0.2 * std::sin(2.0 * kPi * 0.1 * t + m_phase[g]);
            const double breath = m_c.noise * 0.1 * std::sin(2.0 * kPi * 0.25 * t + m_phase[g + 1]);
            const double pulse = m_c.noise * 0.15 * std::sin(2.0 * kPi * (m_c.heartRate / 60.0) * t + m_phase[g + 2]);
            const double moved = motion(t);
            for (std::size_t i = 0; i < m_count + m_short; ++i) {
                const auto z = gaussianPair(hash(m_c.seed, FnirsNoiseStream, s, i));
                const double artefact = moved * m_motionGain[i];
                double hbo = 0.0;
                double hbr = 0.0;
                if (i < m_count) {
                    const double activation = 0.4 * m_weight[i] * slow;
                    hbo = activation + mayer + breath + pulse + m_c.noise * 0.03 * z[0];
                    hbr = -0.3 * activation - 0.3 * mayer - 0.1 * breath + 0.1 * pulse + m_c.noise * 0.03 * z[1];
                } else {
                    // Short channels see the scalp: more systemic physiology, no cortical response
                    hbo = 1.3 * (mayer + breath + pulse) + m_c.noise * 0.03 * z[0];
                    hbr = 1.3 * (-0.3 * mayer - 0.1 * breath + 0.1 * pulse) + m_c.noise * 0.03 * z[1];
                }
                out[2 * i] = static_cast<float>((hbo + artefact) * kFnirsUnit);
                out[2 * i + 1] = static_cast<float>((hbr + 0.6 * artefact) * kFnirsUnit);
            }
            return;
        }
        const Stream noiseStream = m_modality == Modality::Ecog ? EcogNoiseStream : ErgNoiseStream;
        const double noiseRms = m_modality == Modality::Ecog ? 25.0 : 5.0;
        for (std::size_t c = 0; c < m_count; c += 2) {
            const auto z = m_c.noise > 0.0 ? gaussianPair(hash(m_c.seed, noiseStream, s, c / 2)) : std::array<double, 2>{};
            for (std::size_t j = 0; j < 2 && c + j < m_count; ++j) {
                const std::size_t ch = c + j;
                double v = m_c.noise * noiseRms * z[j];
                if (m_modality == Modality::Ecog) {
                    double burst = 0.0;
                    for (std::size_t f = 0; f < 3; ++f) {
                        burst += std::sin(2.0 * kPi * kHighGammaHz[f] * t + m_phase[3 * ch + f]);
                    }
                    v += 4.0 * m_weight[ch] * slow + m_focal[ch] * fast * burst / 3.0;
                } else {
                    v += m_weight[ch] * slow;
                }
                out[ch] = static_cast<float>(v * kEegUnit);
            }
        }
    }

private:
    /** The response to the task blocks at @p t seconds (rest, then task, block seconds each), the HRF @p speed times faster. */
    [[nodiscard]] double block_response(double t, double speed) const noexcept
    {
        const double period = 2.0 * m_c.taskBlock;
        const double horizon = 35.0 / speed + period; // the step response is flat after 32 s
        const auto first = static_cast<std::int64_t>(std::max(0.0, std::floor((t - horizon) / period)));
        const auto last = static_cast<std::int64_t>(std::floor(t / period));
        double response = 0.0;
        for (std::int64_t k = first; k <= last; ++k) {
            const double on = m_c.taskBlock * static_cast<double>(2 * k + 1);
            response += m_hrf.step((t - on) * speed) - m_hrf.step((t - on - m_c.taskBlock) * speed);
        }
        return response;
    }

    /** Motion artefacts at @p t seconds in uM: spikes of 0.25 s and baseline shifts that decay over 15 s. */
    [[nodiscard]] double motion(double t) const noexcept
    {
        if (m_c.fnirsMotion <= 0.0) {
            return 0.0;
        }
        const double period = 60.0 / m_c.fnirsMotion;
        const auto first = static_cast<std::int64_t>(std::max(0.0, std::floor((t - 75.0) / period) - 1.0));
        const auto last = static_cast<std::int64_t>(std::floor(t / period));
        double artefact = 0.0;
        for (std::int64_t k = first; k <= last; ++k) {
            const auto index = static_cast<std::uint64_t>(k);
            const double at = (static_cast<double>(k) + 0.5 + 0.4 * (uniform(hash(m_c.seed, MotionStream, index, 0)) - 0.5)) * period;
            const double dt = t - at;
            if (dt < 0.0) {
                continue;
            }
            const double amplitude = (3.0 + 3.0 * uniform(hash(m_c.seed, MotionStream, index, 1))) * (uniform(hash(m_c.seed, MotionStream, index, 2)) < 0.5 ? -1.0 : 1.0);
            if (uniform(hash(m_c.seed, MotionStream, index, 3)) < 0.6) {
                const double z = dt / 0.1;
                artefact += amplitude * std::exp(-0.5 * z * z);
            } else {
                artefact += 0.5 * amplitude * std::exp(-dt / 15.0);
            }
        }
        return artefact;
    }

    /** Long pairs in a ring around the vertex, 30 mm source to detector; short pairs 8 mm from their source. */
    void layout_optodes()
    {
        const double theta = 40.0 * kPi / 180.0;
        const std::size_t pairs = m_count + m_short;
        m_locations.reserve(pairs);
        m_motionGain.reserve(pairs);
        for (std::size_t i = 0; i < pairs; ++i) {
            const std::size_t ring = i < m_count ? i : (m_count > 0 ? (i - m_count) % m_count : i - m_count);
            const std::size_t ringSize = std::max<std::size_t>(m_count, 1);
            const double phi = 2.0 * kPi * static_cast<double>(ring) / static_cast<double>(ringSize);
            StreamChannelLocation location;
            location.source = on_head(theta, phi);
            location.detector = i < m_count ? on_head(theta, phi + kLongSeparation / (kHeadRadius * std::sin(theta)))
                                            : on_head(theta + kShortSeparation / kHeadRadius, phi);
            std::array<double, 3> middle{};
            double norm = 0.0;
            for (std::size_t k = 0; k < 3; ++k) {
                middle[k] = 0.5 * (location.source[k] + location.detector[k]);
                norm += middle[k] * middle[k];
            }
            for (std::size_t k = 0; k < 3; ++k) {
                location.position[k] = middle[k] * kHeadRadius / std::sqrt(norm);
            }
            m_locations.push_back(location);
            m_motionGain.push_back(0.5 + uniform(hash(m_c.seed, MotionStream, 1000000 + i)));
        }
    }

    /** A seeded vessel tree of the fUS plane and the task region. */
    void draw_vessels()
    {
        const std::size_t width = m_c.fus;
        const std::size_t depth = m_c.fusDepth;
        m_baseline.assign(m_count, 0.2);
        m_region.assign(m_count, 0.0);
        for (std::uint64_t v = 0; v < 10; ++v) {
            const double x0 = uniform(hash(m_c.seed, VesselStream, v, 0)) * static_cast<double>(width);
            const double swing = 0.1 * static_cast<double>(width) * uniform(hash(m_c.seed, VesselStream, v, 1));
            const double cycles = 0.5 + 1.5 * uniform(hash(m_c.seed, VesselStream, v, 2));
            const double phase = 2.0 * kPi * uniform(hash(m_c.seed, VesselStream, v, 3));
            const double strength = 1.0 + uniform(hash(m_c.seed, VesselStream, v, 4));
            for (std::size_t y = 0; y < depth; ++y) {
                const double centre = x0 + swing * std::sin(2.0 * kPi * cycles * static_cast<double>(y) / static_cast<double>(depth) + phase);
                for (std::size_t x = 0; x < width; ++x) {
                    const double d = (static_cast<double>(x) - centre) / 0.8;
                    m_baseline[y * width + x] += strength * std::exp(-0.5 * d * d);
                }
            }
        }
        for (std::size_t y = 0; y < depth; ++y) {
            for (std::size_t x = 0; x < width; ++x) {
                const double dx = (static_cast<double>(x) - 0.65 * static_cast<double>(width)) / (0.12 * static_cast<double>(width));
                const double dy = (static_cast<double>(y) - 0.45 * static_cast<double>(depth)) / (0.10 * static_cast<double>(depth));
                m_region[y * width + x] = std::exp(-0.5 * (dx * dx + dy * dy));
            }
        }
    }

    Config m_c;
    Modality m_modality;
    double m_sfreq;
    std::uint64_t m_ticksPerSample;
    std::uint64_t m_baseTicksPerSample;
    std::size_t m_count;
    std::size_t m_short = 0;
    std::vector<StreamChannelLocation> m_locations;
    std::vector<double> m_motionGain;
    std::vector<double> m_baseline;
    std::vector<double> m_region;
    std::uint64_t m_window = 0;
    std::uint64_t m_pulse = 1;
    std::vector<double> m_phase;
    std::vector<double> m_weight;
    std::vector<double> m_focal;
    Hrf m_hrf;
};

//=============================================================================================================

/** Channel name with a zero-padded 1-based index, e.g. "EEG 001". */
std::string numbered(const char* prefix, std::size_t i)
{
    std::string digits = std::to_string(i + 1);
    return std::string(prefix) + std::string(digits.size() < 3 ? 3 - digits.size() : 0, '0') + digits;
}

/** The name of a further modality's stream. */
const char* modality_name(Modality modality) noexcept
{
    switch (modality) {
        case Modality::Fnirs:
            return "fnirs";
        case Modality::Ecog:
            return "ecog";
        case Modality::Erg:
            return "erg";
        case Modality::Fus:
            return "fus";
    }
    return "";
}

StreamInfo modalityInfo(const Config& c, const ModalityModel& m)
{
    StreamInfo info;
    info.name = modality_name(m.modality());
    info.sourceId = "synthetic:seed=" + std::to_string(c.seed);
    info.format = SampleFormat::Float32;
    info.sfreq = m.sfreq();
    info.eventLabels = {"", "standard", "target", "task"};
    if (m.modality() == Modality::Fus) {
        info.geometry.kind = StreamGeometryKind::ImageFrame;
        info.geometry.shape = {static_cast<std::uint32_t>(c.fus), static_cast<std::uint32_t>(c.fusDepth), 1};
        info.geometry.voxelSize = {kFusPixel, kFusPixel, 0.4};
        // x across the probe, y into the tissue (down), one plane 0.4 mm thick
        const double half = 0.5 * kFusPixel * static_cast<double>(c.fus);
        info.geometry.affine = {kFusPixel, 0.0, 0.0, -half, 0.0, 0.0, 0.4, 0.0, 0.0, -kFusPixel, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0};
        info.geometry.frame = "probe";
    }
    info.channels.reserve(m.channels());
    for (std::size_t i = 0; i < m.channels(); ++i) {
        StreamChannelInfo channel;
        switch (m.modality()) {
            case Modality::Fnirs: {
                const auto [source, detector] = m.optodes(i / 2);
                channel.name = "S" + std::to_string(source) + "_D" + std::to_string(detector) + (i % 2 == 0 ? " hbo" : " hbr");
                channel.kind = StreamChannelKind::Fnirs;
                channel.unit = StreamUnit::Molar;
                channel.location = m.location(i / 2);
                break;
            }
            case Modality::Fus:
                channel.name = "PX " + std::to_string(i % c.fus) + "," + std::to_string(i / c.fus);
                channel.kind = StreamChannelKind::Misc;
                channel.unit = StreamUnit::None;
                break;
            case Modality::Ecog:
                channel.name = numbered("ECOG ", i);
                channel.kind = StreamChannelKind::Ecog;
                channel.unit = StreamUnit::Volt;
                break;
            case Modality::Erg:
                channel.name = numbered("ERG ", i);
                channel.kind = StreamChannelKind::Erg;
                channel.unit = StreamUnit::Volt;
                break;
        }
        info.channels.push_back(std::move(channel));
    }
    return info;
}

StreamInfo streamInfo(const Config& c)
{
    StreamInfo info;
    info.name = "synthetic";
    info.sourceId = "synthetic:seed=" + std::to_string(c.seed);
    info.format = SampleFormat::Float32;
    info.sfreq = c.sfreq;
    info.eventLabels = {"", "standard", "target"};
    auto add = [&info](std::string name, StreamChannelKind kind, StreamUnit unit) {
        StreamChannelInfo channel;
        channel.name = std::move(name);
        channel.kind = kind;
        channel.unit = unit;
        info.channels.push_back(std::move(channel));
    };
    for (std::size_t i = 0; i < c.eeg; ++i) {
        add(numbered("EEG ", i), StreamChannelKind::Eeg, StreamUnit::Volt);
    }
    for (std::size_t i = 0; i < c.meg; ++i) {
        add(numbered("MEG ", i), StreamChannelKind::Meg, StreamUnit::Tesla);
    }
    if (c.stim) {
        add("STI 014", StreamChannelKind::Stim, StreamUnit::None);
    }
    return info;
}

//=============================================================================================================

/** The output stream "trigger_out": one digital output line at the EEG/MEG rate. */
StreamInfo triggerOutInfo(const Config& c)
{
    StreamInfo info;
    info.name = "trigger_out";
    info.sourceId = "synthetic:seed=" + std::to_string(c.seed);
    info.direction = StreamDirection::Output;
    info.format = SampleFormat::Float32;
    info.sfreq = c.sfreq;
    StreamChannelInfo line;
    line.name = "TRG OUT";
    line.kind = StreamChannelKind::TriggerOut;
    line.unit = StreamUnit::None;
    info.channels.push_back(std::move(line));
    return info;
}

//=============================================================================================================

/** A further modality's stream with its producer state. */
struct ModalityStream
{
    ModalityModel model;
    StreamWriter* writer = nullptr;
    std::uint64_t next = 0;  // next sample index; owned by the producer thread while it runs
    std::uint64_t total = 0; // samples in a session of fixed duration, 0 = unbounded
    std::size_t pending = 0; // samples written in the current block, committed after the pacing wait
    std::vector<Trial> trials;
    std::vector<float> frame;
};

class SyntheticBackend final : public DeviceBackend
{
public:
    static StreamExpected<std::unique_ptr<DeviceBackend>> open(const DeviceURI& uri)
    {
        auto config = parseConfig(uri);
        if (!config) {
            return config.error();
        }
        std::unique_ptr<SyntheticBackend> backend(new SyntheticBackend(*config, uri.toString()));
        SampleStreamOptions options;
        options.capacitySamples = 4 * config->block > 65536 ? 4 * config->block : 0;
        auto writer = backend->addInputStream(streamInfo(*config), options);
        if (!writer) {
            return writer.error();
        }
        backend->m_writer = *writer;
        for (const auto& [modality, count] :
             {std::pair{Modality::Fnirs, config->fnirs + config->fnirsShort}, std::pair{Modality::Ecog, config->ecog}, std::pair{Modality::Erg, config->erg},
              std::pair{Modality::Fus, config->fus * config->fusDepth}}) {
            if (count == 0) {
                continue;
            }
            ModalityStream stream{ModalityModel(*config, modality), nullptr, 0, 0, 0, {}, {}};
            auto added = backend->addInputStream(modalityInfo(*config, stream.model));
            if (!added) {
                return added.error();
            }
            stream.writer = *added;
            stream.trials.reserve(backend->m_model.maxTrials(config->block + 2, stream.model.window()));
            stream.frame.resize(stream.model.channels());
            stream.total = config->totalSamples == 0
                ? 0
                : stream.model.sampleAtOrAfter(config->totalSamples);
            backend->m_streams.push_back(std::move(stream));
        }
        if (config->triggerOut) {
            SampleStreamOptions outputOptions;
            outputOptions.capacitySamples = options.capacitySamples;
            auto output = backend->addCapturedOutputStream(triggerOutInfo(*config), outputOptions);
            if (!output) {
                return output.error();
            }
            backend->m_output = *output;
        }
        backend->publishTimebases();
        return std::unique_ptr<DeviceBackend>(std::move(backend));
    }

    ~SyntheticBackend() override
    {
        stop();
    }

    SyntheticBackend(const SyntheticBackend&) = delete;
    SyntheticBackend& operator=(const SyntheticBackend&) = delete;

    DeviceDescription description() const override
    {
        std::string text = "Synthetic oddball session, seed " + std::to_string(m_config.seed);
        for (const ModalityStream& stream : m_streams) {
            constexpr std::array<const char*, 4> names{"fNIRS", "ECoG", "ERG", "fUS"};
            text += ", " + std::string(names[static_cast<std::size_t>(stream.model.modality())]) + " at " +
                std::to_string(static_cast<long long>(stream.model.sfreq())) + " Hz";
        }
        return {"synthetic", "", text, m_uri};
    }

    StreamError start() override
    {
        m_stop.store(false, std::memory_order_relaxed);
#if defined(_WIN32) && defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
        if (m_config.realtime) {
            m_blockTimer.start();
        }
#endif
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
        ClockModel clock;
        clock.sfreq = m_config.sfreq;
        clock.anchorSample = m_next;
        clock.anchorHostNs = now;
        clock.utcOffsetNs =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count() -
            now;
        clock.source = ClockSource::Nominal;
        m_writer->setClock(clock);
        if (m_output != nullptr) {
            m_output->setClock(clock);
        }
        for (ModalityStream& stream : m_streams) {
            clock.sfreq = stream.model.sfreq();
            clock.anchorSample = stream.next;
            stream.writer->setClock(clock);
        }
        m_running.store(true, std::memory_order_release);
        auto thread = start_thread(m_config.thread, [this] { run(); });
        if (!thread) {
            m_running.store(false, std::memory_order_release);
            return thread.error();
        }
        m_thread = std::move(*thread);
        return {};
    }

    /** Electrodes get seeded impedances in a typical range of their kind: wet EEG 2-20 kOhm, ECoG 1-5 kOhm, ERG 5-15 kOhm. */
    StreamExpected<std::vector<ElectrodeImpedance>> measureImpedances(std::chrono::milliseconds /*timeout*/) override
    {
        std::vector<ElectrodeImpedance> out;
        const std::span<const SampleStream> all = streams();
        for (std::size_t s = 0; s < all.size(); ++s) {
            const auto info = all[s].info();
            for (std::size_t c = 0; c < info->channels.size(); ++c) {
                const StreamChannelKind kind = info->channels[c].kind;
                const double u = uniform(hash(m_config.seed, ImpedanceStream, s, c));
                if (kind == StreamChannelKind::Eeg) {
                    out.push_back({s, c, 2e3 + 18e3 * u});
                } else if (kind == StreamChannelKind::Ecog) {
                    out.push_back({s, c, 1e3 + 4e3 * u});
                } else if (kind == StreamChannelKind::Erg) {
                    out.push_back({s, c, 5e3 + 10e3 * u});
                }
            }
        }
        return out;
    }

    /**
     * gain multiplies the EEG/MEG samples from the next block on; inject_event writes a trigger at the next block;
     * refresh_info publishes a new description of the stream (as a device does after re-reading its gains);
     * samples counts what was produced and is reported every second.
     */
    std::vector<DeviceControlInfo> controls() const override
    {
        DeviceControlInfo gain;
        gain.id = "gain";
        gain.label = "Gain";
        gain.group = "Amplifier";
        gain.description = "Multiplies every EEG/MEG sample from the next block on.";
        gain.type = ControlValueType::Double;
        gain.writable = true;
        gain.minimum = 0.0;
        gain.maximum = 1000.0;

        DeviceControlInfo inject;
        inject.id = "inject_event";
        inject.label = "Inject event";
        inject.group = "Triggers";
        inject.description = "Writes an event with the given code at the next block; returns its sample.";
        inject.kind = DeviceControlKind::Command;
        inject.type = ControlValueType::Int;
        inject.when = ControlWhenRunning;
        inject.minimum = 1.0;
        inject.maximum = 65535.0;
        inject.arguments = {ControlValueType::Int};

        DeviceControlInfo refresh;
        refresh.id = "refresh_info";
        refresh.label = "Refresh description";
        refresh.group = "Amplifier";
        refresh.description = "Publishes the stream description again, from the next block on; returns its version.";
        refresh.kind = DeviceControlKind::Command;
        refresh.type = ControlValueType::Int;
        refresh.changesStreamInfo = true;

        DeviceControlInfo samples;
        samples.id = "samples";
        samples.label = "Samples";
        samples.group = "Status";
        samples.description = "Samples of the first stream produced so far, updated every second.";
        samples.kind = DeviceControlKind::Status;
        samples.type = ControlValueType::Int;
        return {gain, inject, refresh, samples};
    }

    StreamExpected<ControlValue> readControl(std::size_t index) override
    {
        switch (index) {
            case kGain:
                return ControlValue(m_requestedGain.load(std::memory_order_relaxed));
            case kSamples:
                return ControlValue(static_cast<std::int64_t>(m_produced.load(std::memory_order_relaxed)));
            default:
                return StreamErrorCode::NotSupported;
        }
    }

    StreamError writeControl(std::size_t index, const ControlValue& value) override
    {
        if (index != kGain) {
            return StreamErrorCode::NotSupported;
        }
        m_requestedGain.store(std::get<double>(value), std::memory_order_relaxed);
        if (!m_running.load(std::memory_order_acquire)) {
            applyGain(m_next); // AcquisitionDevice serializes this with start(): it takes effect with the next sample
        }
        return {};
    }

    StreamExpected<ControlValue> invokeControl(std::size_t index, std::span<const ControlValue> arguments,
                                               std::chrono::milliseconds timeout) override
    {
        if (index == kInject) {
            return request(m_injectCode, std::get<std::int64_t>(arguments[0]), timeout);
        }
        if (index == kRefresh) {
            if (!m_running.load(std::memory_order_acquire)) {
                return refreshInfo(m_next);
            }
            return request(m_refreshRequest, 1, timeout);
        }
        return StreamErrorCode::NotSupported;
    }

    void stop() override
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex); // pairs with the wait in run(), so no wake-up is lost
            m_stop.store(true, std::memory_order_release);
        }
        m_wake.notify_all();
#if defined(_WIN32) && defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
        m_blockTimer.stop();
#endif
        if (m_thread.joinable()) {
            m_thread.join();
        }
        m_running.store(false, std::memory_order_release);
        finishRequests(StreamError(StreamErrorCode::DeviceStopped, "the device stopped before the command ran"));
    }

private:
    static constexpr std::size_t kGain = 0;
    static constexpr std::size_t kInject = 1;
    static constexpr std::size_t kRefresh = 2;
    static constexpr std::size_t kSamples = 3;

    /** A command for the producer thread: posted by invokeControl(), done at the next block. */
    struct Request
    {
        std::int64_t argument = 0;
        bool pending = false;
        bool done = false;
        StreamExpected<ControlValue> result = ControlValue();
    };

    /** Posts @p argument to @p slot and waits until the producer has run it or @p timeout passes. */
    StreamExpected<ControlValue> request(Request& slot, std::int64_t argument, std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> lock(m_requestMutex);
        slot = Request{argument, true, false, ControlValue()};
        m_requestsPending.store(true, std::memory_order_release);
        if (!m_requestDone.wait_for(lock, timeout, [&slot] { return slot.done; })) {
            slot.pending = false;
            return StreamError(StreamErrorCode::Timeout, "the command did not run within the timeout");
        }
        return slot.result;
    }

    /** Fails the commands still waiting, e.g. after stop(). */
    void finishRequests(const StreamError& error)
    {
        std::lock_guard<std::mutex> lock(m_requestMutex);
        for (Request* slot : {&m_injectCode, &m_refreshRequest}) {
            if (slot->pending) {
                slot->pending = false;
                slot->done = true;
                slot->result = error;
            }
        }
        m_requestDone.notify_all();
    }

    /** Applies a changed gain from @p sample on and reports it. */
    void applyGain(std::uint64_t sample)
    {
        const double gain = m_requestedGain.load(std::memory_order_relaxed);
        if (gain == m_gain) {
            return;
        }
        m_gain = gain;
        DeviceControlEvent event;
        event.kind = DeviceControlEventKind::ValueChanged;
        event.control = kGain;
        event.value = gain;
        event.sample = sample;
        publishControlEvent(event);
    }

    /** Publishes the stream description again from @p sample on; returns its version. */
    StreamExpected<ControlValue> refreshInfo(std::uint64_t sample)
    {
        StreamInfo info = *m_writer->stream().info();
        const StreamError updated = m_writer->updateInfo(std::move(info), sample);
        if (!updated.ok()) {
            return updated;
        }
        const auto version = static_cast<std::int64_t>(m_writer->stream().info()->version);
        DeviceControlEvent event;
        event.kind = DeviceControlEventKind::Alert;
        event.control = kRefresh;
        event.value = version;
        event.sample = sample;
        event.setMessage("stream description refreshed, version " + std::to_string(version));
        publishControlEvent(event);
        return ControlValue(version);
    }

    /** Runs the posted commands at the start of the block at @p sample; returns the event code to inject, if any. */
    std::int64_t serveRequests(std::uint64_t sample)
    {
        if (!m_requestsPending.load(std::memory_order_acquire)) {
            return 0;
        }
        std::int64_t inject = 0;
        {
            std::lock_guard<std::mutex> lock(m_requestMutex);
            m_requestsPending.store(false, std::memory_order_relaxed);
            if (m_injectCode.pending) {
                inject = m_injectCode.argument;
                m_injectCode.pending = false;
                m_injectCode.done = true;
                m_injectCode.result = ControlValue(static_cast<std::int64_t>(sample));
            }
            if (m_refreshRequest.pending) {
                m_refreshRequest.pending = false;
                m_refreshRequest.done = true;
                m_refreshRequest.result = refreshInfo(sample);
            }
        }
        m_requestDone.notify_all();
        if (inject != 0) {
            DeviceControlEvent event;
            event.kind = DeviceControlEventKind::CommandDone;
            event.control = kInject;
            event.value = static_cast<std::int64_t>(sample);
            event.sample = sample;
            publishControlEvent(event);
        }
        return inject;
    }

    /** Reports the sample count about once a second of stream time. */
    void reportProgress(std::uint64_t produced)
    {
        m_produced.store(produced, std::memory_order_relaxed);
        const auto second = static_cast<std::uint64_t>(m_config.sfreq);
        if (second > 0 && produced / second != m_reportedSecond) {
            m_reportedSecond = produced / second;
            DeviceControlEvent event;
            event.kind = DeviceControlEventKind::Status;
            event.control = kSamples;
            event.value = static_cast<std::int64_t>(produced);
            event.sample = produced;
            publishControlEvent(event);
        }
    }

    SyntheticBackend(const Config& config, std::string uri)
    : m_config(config)
    , m_model(config)
    , m_uri(std::move(uri))
    , m_scaledChannels(config.eeg + config.meg)
    {
    }

    /** All streams are one clock domain, private to this device; sample 0 of every stream starts at tick 0. */
    void publishTimebases()
    {
        if (m_config.ticksPerSecond == 0) {
            return;
        }
        static std::atomic<std::uint64_t> devices{0};
        StreamTimebase timebase;
        timebase.domain = clock_domain_id("synthetic:" + std::to_string(devices.fetch_add(1)) + ":" + m_uri);
        timebase.ticksPerSecond = m_config.ticksPerSecond;
        timebase.ticksPerSample = m_config.ticksPerSecond / static_cast<std::uint64_t>(m_config.sfreq);
        timebase.lock = ClockLockState::PhaseLocked;
        m_writer->stream().setTimebase(timebase);
        if (m_output != nullptr) {
            m_output->setTimebase(timebase);
        }
        for (ModalityStream& stream : m_streams) {
            timebase.ticksPerSample = stream.model.ticksPerSample();
            stream.writer->stream().setTimebase(timebase);
        }
    }

    /** Sets the samples of @p stream up to the instant of EEG/MEG sample @p end (exclusive) as pending. */
    static void plan(ModalityStream& stream, std::uint64_t end)
    {
        std::uint64_t until = stream.model.sampleAtOrAfter(end);
        if (stream.total > 0) {
            until = std::min(until, stream.total);
        }
        stream.pending = until > stream.next ? static_cast<std::size_t>(until - stream.next) : 0;
    }

    /**
     * Waits until every stream can take its next block, so a gating reader (backpressure) on one stream
     * never blocks while another stream's block is reserved; returns false on stop() or an error.
     */
    bool waitForSpace(std::size_t n)
    {
        constexpr std::chrono::milliseconds kPoll(20);
        while (!m_stop.load(std::memory_order_acquire)) {
            StreamError e = m_writer->waitForSpace(n, kPoll);
            for (ModalityStream& stream : m_streams) {
                if (e.ok()) {
                    e = stream.writer->waitForSpace(stream.pending, kPoll);
                }
            }
            if (e.ok()) {
                return true;
            }
            if (e.code() != StreamErrorCode::Timeout) {
                reportError(e);
                return false;
            }
        }
        return false;
    }

    /** trigger_out=1: emits (and records back) the output up to sample @p end; false after an error. */
    bool emitOutput(std::uint64_t end)
    {
        if (m_output == nullptr || m_output->position() >= end) {
            return true;
        }
        const StreamError played = m_output->play(static_cast<std::size_t>(end - m_output->position()));
        if (!played.ok()) {
            reportError(played);
            return false;
        }
        return true;
    }

    /** Writes the pending samples of @p stream; commit() follows. */
    bool generate(ModalityStream& stream)
    {
        if (stream.pending == 0) {
            return true;
        }
        const std::uint64_t until = stream.next + stream.pending;
        auto view = stream.writer->beginWrite(stream.pending);
        if (!view) {
            reportError(view.error());
            return false;
        }
        const auto [first, last] = stream.model.baseRange(stream.next, until - 1);
        m_model.trials(first, last, stream.model.window(), stream.trials);
        std::uint64_t s = stream.next;
        for (std::size_t p = 0; p < view->partCount(); ++p) {
            const SampleBlockWritePart& part = view->part(p);
            for (std::size_t i = 0; i < part.samples; ++i, ++s) {
                stream.model.frame(s, stream.trials, stream.frame.data());
                std::memcpy(part.at(0, i), stream.frame.data(), stream.frame.size() * sizeof(float));
            }
        }
        return true;
    }

    bool commit(ModalityStream& stream)
    {
        if (stream.pending == 0) {
            return true;
        }
        const std::uint64_t end = stream.next + stream.pending;
        const bool haemodynamic = stream.model.modality() == Modality::Fnirs || stream.model.modality() == Modality::Fus;
        if (m_config.blocks && haemodynamic) {
            // Task blocks instead of trials: an event at the start of every block of task
            const double period = 2.0 * m_config.taskBlock;
            const double from = static_cast<double>(stream.next) / stream.model.sfreq();
            for (auto k = static_cast<std::int64_t>(std::max(0.0, std::floor(from / period) - 1.0));; ++k) {
                const std::uint64_t onset = stream.model.sampleAtOrAfterTime(m_config.taskBlock * static_cast<double>(2 * k + 1));
                if (onset >= end) {
                    break;
                }
                if (onset < stream.next) {
                    continue;
                }
                const auto duration = static_cast<std::uint32_t>(std::llround(m_config.taskBlock * stream.model.sfreq()));
                if (const StreamError pushed = stream.writer->pushEvent({onset, duration, kTask}); !pushed.ok()) {
                    reportError(pushed);
                    return false;
                }
            }
            stream.writer->commit(stream.pending);
            stream.next = end;
            return true;
        }
        for (const Trial& t : stream.trials) {
            const std::uint64_t sample = stream.model.sampleAtOrAfter(t.onset);
            if (sample >= stream.next && sample < end) {
                const StreamError pushed =
                    stream.writer->pushEvent({sample, static_cast<std::uint32_t>(stream.model.pulse()), t.code});
                if (!pushed.ok()) {
                    reportError(pushed);
                    return false;
                }
            }
        }
        stream.writer->commit(stream.pending);
        stream.next = end;
        return true;
    }

    void run()
    {
        const std::size_t channels = m_model.channels();
        std::vector<float> frame(channels);
        std::vector<Trial> trials;
        trials.reserve(m_model.maxTrials(m_config.block));
        const Clock::time_point start = Clock::now();
        const std::uint64_t startSample = m_next;
        while (true) {
            std::size_t n = m_config.block;
            if (m_config.totalSamples > 0) {
                if (m_next >= m_config.totalSamples) {
                    m_writer->finish();
                    if (m_output != nullptr) {
                        m_output->finish();
                    }
                    for (ModalityStream& stream : m_streams) {
                        stream.writer->finish();
                    }
                    return;
                }
                n = static_cast<std::size_t>(std::min<std::uint64_t>(n, m_config.totalSamples - m_next));
            }
            for (ModalityStream& stream : m_streams) {
                plan(stream, m_next + n);
            }
            // The output of the first period leaves as it starts (later periods: before the block before them is committed)
            if (!emitOutput(m_next + n)) {
                return;
            }
            if (!waitForSpace(n)) {
                return; // stopped; nothing reserved
            }
            applyGain(m_next);
            const std::int64_t inject = serveRequests(m_next);
            auto view = m_writer->beginWrite(n);
            if (!view) {
                reportError(view.error());
                return;
            }
            m_model.trials(m_next, m_next + n - 1, trials);
            const auto gain = static_cast<float>(m_gain);
            std::uint64_t s = m_next;
            for (std::size_t p = 0; p < view->partCount(); ++p) {
                const SampleBlockWritePart& part = view->part(p);
                for (std::size_t i = 0; i < part.samples; ++i, ++s) {
                    m_model.frame(s, trials, frame.data());
                    if (gain != 1.0f) {
                        for (std::size_t c = 0; c < m_scaledChannels; ++c) {
                            frame[c] *= gain;
                        }
                    }
                    std::memcpy(part.at(0, i), frame.data(), channels * sizeof(float));
                }
            }
            for (ModalityStream& stream : m_streams) {
                if (!generate(stream)) {
                    return;
                }
            }

            if (m_config.realtime) {
                const std::chrono::duration<double> due(static_cast<double>(m_next + n - startSample) /
                                                        (m_config.sfreq * m_config.speed));
                const auto deadline = start + std::chrono::duration_cast<Clock::duration>(due);
                wait_for_block(deadline);
            }
            if (m_stop.load(std::memory_order_acquire)) {
                return; // the block is dropped in every stream; a restart regenerates it
            }

            for (const Trial& t : trials) {
                if (t.onset >= m_next && t.onset < m_next + n) {
                    const StreamError pushed = m_writer->pushEvent({t.onset, static_cast<std::uint32_t>(m_config.pulse), t.code});
                    if (!pushed.ok()) {
                        reportError(pushed);
                        return;
                    }
                }
            }
            if (inject != 0) {
                const StreamError pushed = m_writer->pushEvent({m_next, static_cast<std::uint32_t>(m_config.pulse),
                                                                static_cast<std::int32_t>(inject)});
                if (!pushed.ok()) {
                    reportError(pushed);
                    return;
                }
            }
            // The device takes the output of the next period before it hands over this block, so an application that
            // reacts to the block can reach the period after next at the earliest, however fast it is
            if (!emitOutput(m_next + 2 * n)) {
                return;
            }
            m_writer->commit(n);
            m_next += n;
            reportProgress(m_next);
            for (ModalityStream& stream : m_streams) {
                if (!commit(stream)) {
                    return;
                }
            }
        }
    }

    void wait_for_block(Clock::time_point deadline)
    {
#if defined(_WIN32) && defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
        if (m_blockTimer.wait_until(deadline)) {
            return;
        }
#endif
        std::unique_lock<std::mutex> lock(m_mutex);
        m_wake.wait_until(lock, deadline, [this] { return m_stop.load(std::memory_order_acquire); });
    }

    Config m_config;
    Model m_model;
    std::string m_uri;
    StreamWriter* m_writer = nullptr;
    OutputCapture* m_output = nullptr; // trigger_out=1: played and recorded back by the producer thread
    std::uint64_t m_next = 0;          // next sample index; owned by the producer thread while it runs
    std::vector<ModalityStream> m_streams;
#if defined(_WIN32) && defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
    WindowsBlockTimer m_blockTimer;
#endif
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::atomic<bool> m_stop{false};
    // Controls
    std::size_t m_scaledChannels = 0;         // EEG and MEG come first; the trigger channel is not scaled
    std::atomic<double> m_requestedGain{1.0}; // set by writeControl()
    double m_gain = 1.0;                      // in effect; owned by the producer while it runs
    std::atomic<bool> m_running{false};
    std::atomic<std::uint64_t> m_produced{0};
    std::uint64_t m_reportedSecond = 0;
    std::mutex m_requestMutex;
    std::condition_variable m_requestDone;
    std::atomic<bool> m_requestsPending{false};
    Request m_injectCode;
    Request m_refreshRequest;
};

//=============================================================================================================

DeviceSchemeInfo schemeInfo()
{
    DeviceSchemeInfo info;
    info.scheme = "synthetic";
    info.description = "Seeded oddball EEG/MEG session: noise, an alpha rhythm and evoked responses (N100, P200; "
                       "P300 on targets) with trigger events; optional fNIRS (with optode positions, short channels, "
                       "physiology and motion artefacts), functional ultrasound, ECoG and ERG streams at their own "
                       "rates on the same clock.";
    info.exampleUri = "synthetic://";
    info.parameters = {
        {"eeg", "int", "8", "EEG channels (V)."},
        {"meg", "int", "0", "Magnetometer channels (T)."},
        {"stim", "bool", "1", "Add the trigger channel STI 014."},
        {"sfreq", "double", "1000", "Sampling rate in Hz."},
        {"block", "int", "auto", "Samples per block; auto = 10 ms."},
        {"realtime", "bool", "1",
         "Pace blocks by the clock. 0 generates as fast as possible, so readers lose samples once they fall a "
         "whole ring behind, except a gating reader, which the session waits for (lossless replay)."},
        {"speed", "double", "1", "Pacing factor of realtime, e.g. 100 replays a session 100 times faster."},
        {"duration", "double", "0", "Session length in seconds, then end of stream; 0 runs until stopped."},
        {"seed", "int", "0", "Seed; equal seeds give bit-identical data."},
        {"cpus", "string", "", "Comma-separated CPUs for the producer thread, e.g. those of the ring's NUMA node."},
        {"priority", "string", "normal", "Producer thread priority: normal, high or realtime."},
        {"noise", "double", "1",
         "Gain of the background noise (1 = 10 uV / 200 fT rms EEG/MEG, 25 uV ECoG, 5 uV ERG; fNIRS: physiology and "
         "measurement noise)."},
        {"alpha", "double", "10", "Frequency of the background rhythm in Hz; 0 disables it."},
        {"interval", "double", "1", "Stimulus onset asynchrony in seconds (plus up to 10 % jitter); 0 disables trials."},
        {"targets", "double", "0.2", "Probability that a trial is a target."},
        {"evoked", "double", "1", "Gain of the evoked responses."},
        {"fnirs", "int", "0", "fNIRS source-detector pairs (HbO and HbR in M), stream \"fnirs\"."},
        {"fnirs_sfreq", "double", "10", "fNIRS sampling rate in whole Hz, above twice the heart rate."},
        {"fnirs_short", "int", "0", "fNIRS short-separation pairs (8 mm, scalp physiology only), after the long pairs."},
        {"fnirs_motion", "double", "0", "fNIRS motion artefacts per minute: spikes and decaying baseline shifts on every channel."},
        {"heart_rate", "double", "60", "Heart rate in beats per minute: the cardiac pulsation of fNIRS."},
        {"fus", "int", "0", "Functional ultrasound: power-Doppler frames this many pixels of 0.1 mm across, stream \"fus\"."},
        {"fus_depth", "int", "0", "Pixels of a fUS frame in depth; 0 as many as across."},
        {"fus_sfreq", "double", "5", "fUS frame rate in whole Hz."},
        {"design", "enum:events|blocks", "events",
         "What fNIRS and fUS answer: the trials (events) or task blocks (blocks, marked by events with code 3)."},
        {"task_block", "double", "20", "design=blocks: seconds of rest, then of task, alternating."},
        {"ecog", "int", "0", "ECoG contacts (V), stream \"ecog\"."},
        {"ecog_sfreq", "double", "2000", "ECoG sampling rate in whole Hz, at least 300 (high gamma up to 140 Hz)."},
        {"erg", "int", "0", "ERG electrodes (V), stream \"erg\"."},
        {"erg_sfreq", "double", "2000", "ERG sampling rate in whole Hz, at least 300 (oscillatory potentials at 120 Hz)."},
        {"trigger_out", "bool", "0",
         "Add the output stream \"trigger_out\" (one digital line \"TRG OUT\" at sfreq) and record what it emits in the "
         "input stream \"trigger_out_capture\" on the clock of the EEG/MEG stream (a trigger output wired back to a "
         "trigger input). Like a device with a FIFO of one block, it takes the output of the next block's period "
         "before it hands over a block, so an output written in reaction to a block lands in the period after next "
         "at the earliest."},
    };
    return info;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

StreamError mne::detail::register_synthetic_scheme(DeviceRegistry& registry)
{
    return registry.registerScheme(schemeInfo(), &SyntheticBackend::open, [](std::chrono::milliseconds) {
        return std::vector<DiscoveredDevice>{
            {"synthetic://", "Synthetic oddball session", "synthetic", "8 EEG + STI 014, 1000 Hz, seeded", true}};
    });
}
