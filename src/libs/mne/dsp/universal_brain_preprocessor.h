//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     universal_brain_preprocessor.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    UniversalBrainPreprocessor: the inputs of the Universal Brain Model encoder from an EEG or MEG recording.
 *
 * Meta FAIR's Universal Brain Model (UBM, @c facebookresearch/universal-brain) reads a recording as it was prepared
 * in pretraining by the NeuralSet extractors of its tokenizer (@c universal_brain.load_processor, presets
 * @c eeg_200hz and @c meg_200hz). The steps, in the order of @c neuralset.extractors.MneRaw:
 *
 * 1. the channels of the device: EEG electrodes, or MEG magnetometers and gradiometers (bad channels are kept);
 * 2. notch filters at 50 and 60 Hz and their harmonics up to 300 Hz whose stop band ends below Nyquist
 *    (@c mne.io.Raw.notch_filter, FIR);
 * 3. a 0.1-75 Hz band-pass (@c mne.io.Raw.filter, FIR, the low-pass dropped at or above Nyquist; a recording
 *    shorter than the high-pass filter is refused);
 * 4. resampling to 200 Hz in the frequency domain (@c mne.io.Raw.resample);
 * 5. robust scaling of each channel over the whole recording (median, interquartile range), stored as float32;
 * 6. windows (8 s in pretraining, any multiple of the 0.5-s token of 100 samples) clipped to +/-20.
 *
 * Each channel is described in MNI305 (fsaverage surface RAS) metres: the EEG electrodes by their position, the
 * MEG sensors by their position, direction (the gradient direction of a planar gradiometer, the coil normal of a
 * magnetometer) and type (one-hot magnetometer, gradiometer), MEG through the device to head transform. The head
 * frame reaches MNI305 by MNE-Python's @c fsaverage-trans.fif, as the model was trained (fsaverageHeadToMni305());
 * the subject's own chain head -> MRI -> MNI305 (@c talairach.xfm, TransformSet::headToMniTransform()) can be given
 * instead. Positions carry their frame and mismatched frames are refused.
 */

#ifndef DSP_UNIVERSAL_BRAIN_PREPROCESSOR_H
#define DSP_UNIVERSAL_BRAIN_PREPROCESSOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"

#include <mne/base/error.h>
#include <mne/core/position_set.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Info;
class InferenceTensor;
class Raw;

//=============================================================================================================
/**
 * @brief The device whose input layer of the Universal Brain Model reads a recording.
 * @since 3.0.0
 */
enum class UniversalBrainDevice
{
    Eeg, /**< EEG electrodes, described by their position. */
    Meg  /**< MEG magnetometers and gradiometers, described by position, direction and type. */
};

//=============================================================================================================
/**
 * @brief The preprocessing parameters of the Universal Brain Model, the NeuralSet presets eeg_200hz and meg_200hz.
 *
 * @snippet ex_ubm_preprocessing/main.cpp universal_brain_preprocessor_usage
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT UniversalBrainSettings
{
    double sfreq = 200.0;                            /**< Sampling frequency of the model inputs, Hz. */
    double highpass = 0.1;                           /**< High-pass edge of the band-pass, Hz. */
    double lowpass = 75.0;                           /**< Low-pass edge of the band-pass, Hz. */
    std::vector<double> lineFrequencies{50.0, 60.0}; /**< Line frequencies notched with their harmonics, Hz. */
    double clamp = 20.0;                             /**< Robust-scaled values are clipped to +/- clamp. */
};

//=============================================================================================================
/**
 * A recording after the steps that run on the whole of it (filters, resampling, robust scaling) and the
 * description of its channels; windows() cuts the model inputs from it.
 *
 * @brief A recording prepared for the Universal Brain Model.
 *
 * @snippet ex_ubm_preprocessing/main.cpp universal_brain_preprocessor_usage
 *
 * @since 3.0.0
 */
class DSPSHARED_EXPORT UniversalBrainRecording
{
public:
    /** Samples of one token of a channel, 0.5 s at 200 Hz. @since 3.0.0 */
    static constexpr Eigen::Index tokenSamples = 100;

    UniversalBrainDevice device = UniversalBrainDevice::Eeg; /**< The device of the channels. */
    double sfreq = 200.0;                                    /**< Sampling frequency of data, Hz. */
    double clamp = 20.0;                                     /**< windows() clip to +/- clamp. */
    std::vector<std::string> channelNames;                   /**< The channels, in the order of the recording. */
    Eigen::MatrixXf data;                                    /**< Channels x samples: filtered, resampled, robust-scaled, not clipped. */
    Eigen::VectorXd center;                                  /**< Median of each channel before scaling, SI units (V, T, T/m). */
    Eigen::VectorXd scale;                                   /**< Interquartile range of each channel before scaling, SI units. */
    Eigen::MatrixXf channelFeatures;                         /**< Channels x 3 (EEG) or 8 (MEG), see UniversalBrainPreprocessor. */
    PositionSet positions;                                   /**< The channel positions in MNI305 (FIFFV_MNE_COORD_MNI_TAL), m; unknown NaN. */

    //=========================================================================================================
    /**
     * Cuts windows, as @c universal_brain.Processor does with @p starts and @p duration: the window at start s
     * begins at sample round(s * sfreq) of data and holds round(duration * sfreq) samples, clipped to +/- clamp.
     *
     * @param[in] starts     Window starts in s from the first sample of the recording.
     * @param[in] duration   Window length in s; a multiple of the 0.5-s token (8 s in pretraining).
     *
     * @return The tensor x of shape (windows, channels, samples); InvalidArgument for a window outside the
     *         recording or a length that is no multiple of tokenSamples.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<InferenceTensor> windows(const std::vector<double>& starts, double duration = 8.0) const;

    //=========================================================================================================
    /**
     * @param[in] nWindows   Number of windows.
     *
     * @return The tensor channel_positions of shape (nWindows, channels, features): channelFeatures repeated.
     *
     * @since 3.0.0
     */
    InferenceTensor channelPositions(Eigen::Index nWindows) const;
};

//=============================================================================================================
/**
 * Prepares an EEG or MEG recording for the Universal Brain Model as @c universal_brain.load_processor does
 * (NeuralSet 0.5): the signal steps and the channel description listed in the file comment. The result equals
 * the reference on the MNE sample data within float32 rounding (test_ml_ubm_preprocessing).
 *
 * The channel features: EEG (x, y, z) in MNI305 m; MEG (x, y, z, dx, dy, dz, magnetometer, gradiometer). A
 * channel without a position (all-zero location) gets -0.1 in every feature; when no channel of the recording has
 * a position (MEG without a device to head transform), all positions and directions are 0, the code the model
 * learned for an unknown recording.
 *
 * @brief Inputs of the Universal Brain Model encoder from an EEG or MEG recording.
 *
 * @snippet ex_ubm_preprocessing/main.cpp universal_brain_preprocessor_usage
 *
 * @since 3.0.0
 */
class DSPSHARED_EXPORT UniversalBrainPreprocessor
{
public:
    /** Feature value of a channel without a position (NeuralSet's INVALID_VALUE). @since 3.0.0 */
    static constexpr float unknownPosition = -0.1f;

    //=========================================================================================================
    /**
     * @param[in] device     The device whose channels are read.
     * @param[in] settings   The preprocessing parameters; the defaults are those the model was trained with.
     *
     * @since 3.0.0
     */
    explicit UniversalBrainPreprocessor(UniversalBrainDevice device, UniversalBrainSettings settings = {});

    //=========================================================================================================
    /**
     * Filter and resample a contiguous interval independently of samples outside it. Use the original
     * absolute sample clock, not offsets from the start of the file. Window times start at @p begin.
     *
     * @param[in] raw           Recording in physical units.
     * @param[in] begin         First included sample.
     * @param[in] end           First excluded sample.
     * @param[in] calibration   Earlier training interval with the same channels, or null to fit this interval.
     * @return Prepared interval using the training medians and interquartile ranges when supplied.
     * @since 3.0.0
     */
    [[nodiscard]] Expected<UniversalBrainRecording> prepareSegment(const Raw& raw, std::int64_t begin, std::int64_t end,
                                                                   const UniversalBrainRecording* calibration = nullptr) const;

    //=========================================================================================================
    /**
     * Prepares a recording: the steps on the whole recording and the channel description, with the head frame
     * reaching MNI305 by fsaverageHeadToMni305().
     *
     * @param[in] info   The measurement info.
     * @param[in] data   All channels of @p info x samples at info.sfreq, SI units, one contiguous segment.
     *
     * @return The prepared recording, or InvalidArgument (no channel of the device, data not matching info,
     *         a recording shorter than the high-pass filter, mismatched coordinate frames).
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<UniversalBrainRecording> prepare(const Info& info, const Eigen::MatrixXd& data) const;

    //=========================================================================================================
    /**
     * As prepare(info, data), with the head frame reaching MNI305 by @p headToMni305.
     *
     * @param[in] info           The measurement info.
     * @param[in] data           All channels of @p info x samples at info.sfreq, SI units.
     * @param[in] headToMni305   From head (FIFFV_COORD_HEAD) to MNI305 (FIFFV_MNE_COORD_MNI_TAL) coordinates.
     *
     * @return The prepared recording or why it cannot be prepared.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<UniversalBrainRecording> prepare(const Info& info,
                                                            const Eigen::MatrixXd& data,
                                                            const Transform& headToMni305) const;

    //=========================================================================================================
    /**
     * @param[in] info   The measurement info.
     *
     * @return The rows of the device's channels in @p info, in their order: EEG electrodes, or MEG channels in T
     *         (magnetometers) or T/m (gradiometers); bad channels included, as in the reference.
     *
     * @since 3.0.0
     */
    std::vector<int> picks(const Info& info) const;

    //=========================================================================================================
    /**
     * The signal steps on the device's channels: notch filters, band-pass, resampling and robust scaling.
     *
     * @param[in] data    Channels x samples at @p sfreq, SI units.
     * @param[in] sfreq   Sampling frequency of @p data, Hz.
     *
     * @return The recording with data, center and scale set (channels, features and positions empty).
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<UniversalBrainRecording> processSignals(const Eigen::MatrixXd& data, double sfreq) const;

    //=========================================================================================================
    /**
     * The channel description of the device's channels.
     *
     * @param[in] info           The measurement info.
     * @param[in] headToMni305   From head to MNI305 coordinates.
     * @param[out] positions     The positions of the channels in MNI305, NaN where unknown.
     *
     * @return Channels x 3 (EEG) or 8 (MEG), or InvalidArgument for a transform or channel in another frame.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<Eigen::MatrixXf> channelFeatures(const Info& info,
                                                            const Transform& headToMni305,
                                                            PositionSet& positions) const;

    //=========================================================================================================
    /**
     * @param[in] sfreq             Sampling frequency, Hz.
     * @param[in] lineFrequencies   Line frequencies, Hz.
     *
     * @return The notched frequencies: each line frequency and its harmonics below min(Nyquist, 301 Hz) whose
     *         stop band f * 1.0025 + 0.5 Hz ends below Nyquist, line by line as NeuralSet lists them.
     *
     * @since 3.0.0
     */
    static std::vector<double> notchFrequencies(double sfreq, const std::vector<double>& lineFrequencies);

    //=========================================================================================================
    /**
     * @return The transform from MNE's head frame to MNI305, the surface RAS of fsaverage: MNE-Python's
     *         @c fsaverage-trans.fif, which puts the head frame's nasion and preauricular points on
     *         fsaverage's. Rigid; exact for montages on fsaverage, an approximation (head size ignored) for a
     *         digitised head. This is how the Universal Brain Model places every channel.
     *
     * @since 3.0.0
     */
    static Transform fsaverageHeadToMni305();

    /** @return The settings. @since 3.0.0 */
    const UniversalBrainSettings& settings() const noexcept
    {
        return m_settings;
    }

    /** @return The device. @since 3.0.0 */
    UniversalBrainDevice device() const noexcept
    {
        return m_device;
    }

private:
    UniversalBrainDevice m_device;
    UniversalBrainSettings m_settings;
};

} // namespace mne

#endif // DSP_UNIVERSAL_BRAIN_PREPROCESSOR_H
