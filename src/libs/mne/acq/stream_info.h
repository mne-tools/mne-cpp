//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_info.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    StreamInfo: direction, format, layout, rate and per-channel description of one stream.
 *
 * A stream is either an input (device -> host: EEG, MEG, MR receive coils) or an output (host ->
 * device: electrical or magnetic stimulation waveforms, audio/visual stimuli, trigger lines, RF
 * transmit pulses). Both are described by the same structure and carried by the same ring.
 *
 * The description can be converted to and from mne::Info without loss (fiff/stream_info_conversion.h) and
 * also describes what FIFF cannot, such as segmented complex-valued MR data. Nothing is guessed:
 * an unknown unit is StreamUnit::Unknown, an unknown range is NaN, an irregular stream has sfreq 0.
 * Metadata changes are versioned at a sample index (@c version, @c validFromSample).
 *
 * MR receive (32 coils, 512-sample readouts, ISMRMRD header per readout) and RF transmit:
 * @code
 * mne::StreamInfo rx;
 * rx.name = "rx";
 * rx.direction = mne::StreamDirection::Input;
 * rx.format = mne::SampleFormat::ComplexInt16;
 * rx.layout = mne::SampleLayout::Planar;                    // one DMA buffer per coil
 * rx.sfreq = 1.0e6;                                         // 1 us dwell time
 * mne::StreamChannelInfo coil;
 * coil.kind = mne::StreamChannelKind::MrReceive;
 * coil.unit = mne::StreamUnit::Volt;
 * coil.scale = 1.0 / 32768.0;                               // ADC full scale -> 1 V
 * for (int c = 0; c < 32; ++c) {
 *     coil.name = "coil" + std::to_string(c);
 *     rx.channels.push_back(coil);
 * }
 * rx.segmentation.mode = mne::StreamSegmentation::Mode::Triggered;
 * rx.segmentation.samplesPerSegment = 512;
 * rx.segmentation.headerBytes = 340;                        // sizeof(ISMRMRD_AcquisitionHeader)
 * rx.segmentation.headerSchema = "ismrmrd.AcquisitionHeader/1";
 * rx.clockDomain = "spectrum:12345";                        // set by the backend: the clock-master card
 *
 * mne::StreamInfo tx = rx;                              // same card, transmit path
 * tx.name = "tx";
 * tx.direction = mne::StreamDirection::Output;
 * tx.format = mne::SampleFormat::ComplexInt16;
 * tx.channels[0].digitalBits = 1;                           // bit 15 of the I word drives the T/R switch
 * tx.bitFields.push_back({"tr_switch", 0, 15, 1, mne::StreamChannelKind::RfSwitch});
 * tx.channels.resize(1);
 * tx.channels[0].name = "rf0";
 * tx.channels[0].kind = mne::StreamChannelKind::MrTransmit;
 * tx.channels[0].scale = 1.0;
 * tx.segmentation.samplesPerSegment = 0;                    // pulses of variable length
 * tx.underrunFill = mne::UnderrunFill::Zero;          // never hold an RF amplitude
 * @endcode
 */

#ifndef ACQ_STREAM_INFO_H
#define ACQ_STREAM_INFO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_global.h"
#include "sample_format.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Direction of a stream as seen from the host.
 */
enum class StreamDirection : std::uint8_t
{
    Input = 0, /**< Device produces, host readers consume. The producer never waits. */
    Output = 1 /**< Host writer produces, the device consumes. The writer waits for space, never overwrites unplayed samples. */
};

//=============================================================================================================
/**
 * What an output device emits when the writer has not committed the sample it has to play.
 */
enum class UnderrunFill : std::uint8_t
{
    Zero = 0,    /**< Emit the zero raw value (safe default for stimulation and RF, and the default for outputs that reach a person). */
    HoldLast = 1 /**< Repeat the last committed sample per channel (DC levels, trigger lines); for outputs that reach a person (reaches_person()) only with StreamInfo::holdLastDeclared. */
};

//=============================================================================================================
/**
 * Signal kind of a channel. Mapped to and from FIFF channel kinds by fiff/stream_info_conversion.h.
 */
enum class StreamChannelKind : std::uint8_t
{
    Unknown = 0,
    Eeg,
    Meg, /**< Magnetometer or gradiometer; FIFF coil type distinguishes them. */
    Opm, /**< Optically pumped magnetometer. */
    Ecg,
    Eog,
    Erg, /**< Electroretinogram. */
    Emg,
    Seeg,
    Ecog,
    Dbs,
    Fnirs,
    Respiration,
    Gsr,
    Stim, /**< Trigger / digital input channel carrying event codes. */
    Accelerometer,
    Gyroscope,
    Temperature,
    Timestamp, /**< Device timestamp row (e.g. BrainFlow timestamp channel). */
    Marker,    /**< Device marker row; also delivered as StreamEvent. */
    MrReceive, /**< MR receive-coil channel. */
    // Output kinds
    StimCurrent,  /**< Electrical stimulation current (tACS/tDCS, DBS, intracortical). */
    StimVoltage,  /**< Electrical stimulation voltage. */
    MagneticStim, /**< TMS coil drive or amplitude command. */
    Audio,        /**< Acoustic stimulus. */
    Light,        /**< Optical / optogenetic stimulus intensity. */
    TriggerOut,   /**< Digital output line(s). */
    MrTransmit,   /**< RF transmit channel. */
    MrGradient,   /**< Gradient waveform channel. */
    RfSwitch,     /**< T/R switch, RF blanking or ADC gate line. */
    ClockSync,    /**< Recorded sync / reference marker used to verify a clock domain (verify()). */
    Misc,
    Position,   /**< Coordinate of a tracked sensor, e.g. a digitizer stylus (metres). */
    Orientation /**< Quaternion component of a tracked sensor's orientation. */
};

//=============================================================================================================
/**
 * SI unit of the physical value of a channel (value = raw * scale + offset, times 10^unitExponent).
 */
enum class StreamUnit : std::uint8_t
{
    Unknown = 0, /**< Not stated by the source; never guessed. */
    None,        /**< Dimensionless (counts, trigger codes). */
    Volt,
    Ampere,
    Tesla,
    TeslaPerMeter,
    AmpereMeter,
    MeterPerSecondSquared,
    RadianPerSecond,
    DegreeCelsius,
    Second,
    Ohm,
    Watt,
    Pascal, /**< Sound pressure. */
    Molar,  /**< fNIRS concentrations. */
    Meter
};

//=============================================================================================================
/**
 * FIFF-specific channel fields, kept so that ChannelInfo round-trips without loss. Plain integers and
 * floats with FIFF semantics (FIFFV_* constants), so no FIFF header is needed.
 */
struct FIFFChannelExtension
{
    int kind = 0;                /**< FIFFV_*_CH. */
    int coilType = 0;            /**< FIFFV_COIL_*. */
    int logicalNo = 0;           /**< logno. */
    int scannerNo = 0;           /**< scanno. */
    int unit = 0;                /**< FIFF_UNIT_*. */
    int unitMul = 0;             /**< FIFF_UNITM_*. */
    int coordFrame = 0;          /**< FIFFV_COORD_*. */
    float cal = 1.0f;            /**< FIFF cal. */
    float range = 1.0f;          /**< FIFF range. */
    std::array<float, 12> loc{}; /**< Position r0 and orientation ex, ey, ez. */
};

//=============================================================================================================
/**
 * Where a channel's sensor is, in metres of the head coordinate frame (FIFF's FIFFV_COORD_HEAD): an EEG electrode at
 * its position; an fNIRS channel at the midpoint of its source and detector optodes, which are given too, as
 * MNE-Python stores them in the loc of an fNIRS channel.
 *
 * @brief Position of a channel's sensor and, for fNIRS, of its source and detector optodes.
 *
 * @snippet ex_acq_devices/main.cpp acq_devices_modalities
 *
 * @since 3.0.0
 */
struct StreamChannelLocation
{
    std::array<double, 3> position{}; /**< Sensor position in m; an fNIRS channel: the midpoint of source and detector. */
    std::array<double, 3> source{};   /**< fNIRS: position of the source optode in m. */
    std::array<double, 3> detector{}; /**< fNIRS: position of the detector optode in m. */

    /**
     * @param[in] other   Another location.
     *
     * @return Whether both are the same.
     */
    bool operator==(const StreamChannelLocation& other) const = default;
};

//=============================================================================================================
/**
 * Description of one channel. For output channels, rangeMin/rangeMax are the safety limits the encoder
 * saturates to.
 *
 * @snippet ex_acq_performance/main.cpp acq_stream_info
 */
struct StreamChannelInfo
{
    std::string name;                                           /**< Unique within the stream. */
    StreamChannelKind kind = StreamChannelKind::Unknown;        /**< Signal kind. */
    StreamUnit unit = StreamUnit::Unknown;                      /**< SI unit of the physical value. */
    int unitExponent = 0;                                       /**< Power of ten of the unit (e.g. -6 for uV). */
    double scale = 1.0;                                         /**< Physical = raw * scale + offset. */
    double offset = 0.0;                                        /**< See scale. */
    double rangeMin = std::numeric_limits<double>::quiet_NaN(); /**< Physical range, NaN if unknown. */
    double rangeMax = std::numeric_limits<double>::quiet_NaN(); /**< Physical range, NaN if unknown. */
    std::optional<FIFFChannelExtension> fiff;                   /**< Present for FIFF-described channels. */
    std::uint8_t digitalBits = 0;                               /**< Integer formats: top bits of the word used by bitFields; the analog value is the remaining low bits. */
    std::optional<StreamChannelLocation> location;              /**< Where the sensor is (an EEG electrode, an fNIRS channel and its optodes); none if unknown. @since 3.0.0 */
    double wavelength = 0.0;                                    /**< fNIRS intensity and optical density channels: the light's wavelength in nm; 0 for other channels and haemoglobin concentrations. @since 3.0.0 */
};

//=============================================================================================================
/**
 * Segmentation of a stream: continuous, or segments (triggered readouts, RF pulses, epochs) each with
 * a header delivered alongside the samples.
 */
struct StreamSegmentation
{
    /** Continuous or segmented. */
    enum class Mode : std::uint8_t
    {
        Continuous = 0, /**< No segment headers. */
        Triggered = 1   /**< Samples come in segments started by a trigger; each has a SegmentHeader. */
    };

    Mode mode = Mode::Continuous;        /**< Continuous or segmented. */
    std::uint32_t samplesPerSegment = 0; /**< Fixed segment length, 0 for variable length. */
    std::uint32_t headerBytes = 0;       /**< Size of the device-specific header payload per segment. */
    std::string headerSchema;            /**< Payload format, e.g. "ismrmrd.AcquisitionHeader/1". */
};

//=============================================================================================================
/**
 * A digital line carried inside the sample word of an integer stream, sample-synchronous with the analog
 * value (marker outputs of AWG cards, T/R switch and blanking lines, recorded sync markers).
 *
 * Packing follows the hardware (Spectrum SPCM_XMODE_DIGOUTSRC_BIT15..BIT12 for output, SPC_DIGMODE for
 * input): the lines occupy the top StreamChannelInfo::digitalBits bits of the channel's word, allocated
 * from bit 15 downwards; the analog value is the remaining low bits in two's complement, i.e. the
 * full-scale value shifted right by digitalBits. decode()/encode() undo/apply that shift, so
 * StreamChannelInfo::scale stays the full-word scale; decode_bits()/encode_bits() touch only the fields.
 * For complex int16 the field lives in the I component.
 */
struct SampleBitField
{
    std::string name;                                       /**< e.g. "tr_switch", "sync". */
    std::uint32_t channel = 0;                              /**< Channel whose sample word carries the field. */
    std::uint8_t firstBit = 0;                              /**< Least significant bit of the field. */
    std::uint8_t width = 1;                                 /**< Bits in the field. */
    StreamChannelKind kind = StreamChannelKind::TriggerOut; /**< RfSwitch, ClockSync, Stim, TriggerOut, ... */
};

//=============================================================================================================
/**
 * Opaque, schema-tagged metadata block that a bridge needs for a lossless round trip
 * (e.g. "fiff.MeasInfo/1" written by fiff/stream_info_conversion.h, "ismrmrd.Header/1").
 */
struct StreamExtension
{
    std::string schema;          /**< Identifier and version of the payload format. */
    std::vector<std::byte> data; /**< Serialized payload. */
};

//=============================================================================================================
/**
 * What the channels of one sample form in space.
 *
 * @since 3.0.0
 */
enum class StreamGeometryKind : std::uint8_t
{
    None = 0,       /**< Channels are sensors (EEG, MEG, fNIRS): no geometry, the default and all FIFF data. */
    ImageFrame = 1, /**< Every sample is a 2-D image (functional ultrasound frame, camera): channels are pixels, nz is 1. */
    Volume = 2,     /**< Every sample is a 3-D volume (real-time fMRI): channels are voxels. */
    KSpace = 3      /**< MR raw data: channels are receive coils, samples are readout points; shape is the encoding matrix. */
};

//=============================================================================================================
/**
 * Where the channels of a stream lie in space when a sample is an image, a volume or a k-space readout (D38).
 *
 * For ImageFrame and Volume the channels are voxels in the order x fastest, then y, then z: channel
 * c = x + nx * (y + ny * z), as NIfTI stores them, so one sample is one frame and a block is a series of frames.
 * The affine maps voxel indices (x, y, z, 1) to millimetres in @c frame, row major. For KSpace the channels are
 * receive coils, the samples readout points; the position of every readout in k-space is device-specific and
 * travels in the segment headers (StreamSegmentation::headerSchema), @c trajectory names how to read it.
 * FIFF has no geometry: streams converted from and to mne::Info have StreamGeometryKind::None.
 *
 * @brief Optional geometry of a stream: frame shape, voxel size and the voxel to millimetre affine.
 *
 * @snippet ex_engine_live/main.cpp engine_live_geometry
 *
 * @since 3.0.0
 */
struct StreamGeometry
{
    StreamGeometryKind kind = StreamGeometryKind::None;                                                            /**< What a sample is. */
    std::array<std::uint32_t, 3> shape{0, 0, 0};                                                                   /**< nx, ny, nz; nz is 1 for an image frame. */
    std::array<double, 3> voxelSize{0.0, 0.0, 0.0};                                                                /**< Voxel edge lengths in mm along x, y, z. */
    std::array<double, 16> affine{1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0}; /**< Voxel (x, y, z, 1) -> mm, 4 x 4 row major. */
    std::string frame;                                                                                             /**< Coordinate frame of the affine, e.g. "scanner" or "head"; empty if unknown. */
    std::string trajectory;                                                                                        /**< KSpace: how the segment headers give each readout's k-space position, e.g. "cartesian" or "ismrmrd.EncodingCounters/1". */

    /** @return Voxels of one frame, nx * ny * nz; 0 without a geometry. */
    [[nodiscard]] std::uint64_t voxelCount() const noexcept
    {
        return kind == StreamGeometryKind::None ? 0 : std::uint64_t{shape[0]} * shape[1] * shape[2];
    }

    /**
     * @param[in] other   Another geometry.
     *
     * @return Whether both are the same.
     */
    bool operator==(const StreamGeometry& other) const = default;
};

//=============================================================================================================
/**
 * Complete description of one stream at one metadata version.
 *
 * @snippet ex_acq_performance/main.cpp acq_stream_info
 */
struct StreamInfo
{
    std::string name;                                            /**< Unique within its source (e.g. "eeg", "stim"). */
    std::string sourceId;                                        /**< Device serial, file path or LSL source id. */
    StreamDirection direction = StreamDirection::Input;          /**< Input or output. */
    SampleFormat format = SampleFormat::Float32;                 /**< Native sample format stored in the ring. */
    SampleLayout layout = SampleLayout::Interleaved;             /**< Ring layout. */
    double sfreq = 0.0;                                          /**< Nominal rate in Hz; 0 for irregular streams. */
    std::vector<StreamChannelInfo> channels;                     /**< One entry per channel, in ring order; may be empty for event-only streams. */
    StreamSegmentation segmentation;                             /**< Continuous unless stated otherwise. */
    UnderrunFill underrunFill = UnderrunFill::Zero;              /**< Output streams: what the device emits on underrun. */
    bool holdLastDeclared = false;                               /**< Output streams that reach a person: the application declares UnderrunFill::HoldLast explicitly; without it they underrun to zero. @since 3.0.0 */
    std::vector<SampleBitField> bitFields;                       /**< Digital lines packed into the top bits of channel words. */
    std::string clockDomain;                                     /**< Clock domain name, e.g. "spectrum:12345"; empty if free-running. */
    std::vector<std::string> eventLabels;                        /**< Optional names of StreamEvent::code values, index = code. */
    std::vector<std::pair<std::string, std::string>> properties; /**< Free-form device properties (firmware, ...). */
    std::vector<StreamExtension> extensions;                     /**< Bridge payloads for lossless round trips. */
    StreamGeometry geometry;                                     /**< What a sample is in space; StreamGeometryKind::None for sensor streams. @since 3.0.0 */

    std::uint32_t version = 0;                       /**< Metadata version; incremented on every change. */
    std::uint64_t validFromSample = 0;               /**< First sample index this version describes. */
    std::optional<std::int32_t> replayFirstSample{}; /**< Original sample at stream zero (including a replay seek); live streams leave this unset. @since 3.0.0 */

    /** @return Number of channels. */
    [[nodiscard]] std::size_t channelCount() const noexcept
    {
        return channels.size();
    }

    /** @return Bytes of one frame (all channels of one sample index). */
    [[nodiscard]] std::size_t frameBytes() const noexcept
    {
        return channels.size() * bytes_per_sample(format);
    }
};

//=============================================================================================================
/**
 * @param[in] kind   A channel kind.
 *
 * @return Whether an output channel of this kind reaches a person: electrical or magnetic stimulation, sound,
 *         light, MR transmit and gradient waveforms.
 *
 * @since 3.0.0
 */
[[nodiscard]] constexpr bool reaches_person(StreamChannelKind kind) noexcept
{
    return kind == StreamChannelKind::StimCurrent || kind == StreamChannelKind::StimVoltage || kind == StreamChannelKind::MagneticStim ||
        kind == StreamChannelKind::Audio || kind == StreamChannelKind::Light || kind == StreamChannelKind::MrTransmit ||
        kind == StreamChannelKind::MrGradient;
}

//=============================================================================================================
/**
 * An output stream that reaches a person underruns to zero unless the application declares otherwise (T14.6, D36):
 * StreamWriter::create(), DeviceBackend::addOutputStream() and StreamWriter::updateInfo() reject an implicit
 * UnderrunFill::HoldLast for it, and accept one with StreamInfo::holdLastDeclared.
 *
 * @param[in] info   A stream description.
 *
 * @return Whether it is an output stream with a channel of a kind that reaches a person.
 *
 * @since 3.0.0
 */
[[nodiscard]] inline bool reaches_person(const StreamInfo& info) noexcept
{
    if (info.direction != StreamDirection::Output) {
        return false;
    }
    for (const StreamChannelInfo& channel : info.channels) {
        if (reaches_person(channel.kind)) {
            return true;
        }
    }
    return false;
}

//=============================================================================================================
/**
 * StreamWriter::create(), DeviceBackend::addOutputStream() and StreamWriter::updateInfo() reject a stream whose
 * geometry does not fit its channels.
 *
 * @param[in] info   A stream description.
 *
 * @return Whether its geometry fits: none; an image frame (nz 1) or a volume with one channel per voxel; or k-space
 *         with a non-empty encoding matrix. Voxel sizes must not be negative.
 *
 * @since 3.0.0
 */
[[nodiscard]] inline bool geometry_fits(const StreamInfo& info) noexcept
{
    const StreamGeometry& geometry = info.geometry;
    if (geometry.kind == StreamGeometryKind::None) {
        return true;
    }
    for (const double size : geometry.voxelSize) {
        if (!(size >= 0.0)) {
            return false;
        }
    }
    if (geometry.kind == StreamGeometryKind::KSpace) {
        return geometry.shape[0] > 0 && geometry.shape[1] > 0 && geometry.shape[2] > 0;
    }
    return (geometry.kind != StreamGeometryKind::ImageFrame || geometry.shape[2] == 1) && geometry.voxelCount() == info.channels.size();
}

} // namespace mne

#endif // ACQ_STREAM_INFO_H
