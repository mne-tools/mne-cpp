//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     fiffanonymizer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Wayne Mead <wayne.mead@uth.tmc.edu>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           John C. Mosher <John.C.Mosher@uth.tmc.edu>
 * @since    0.1.0
 * @date     August, 2019
 * @brief    FiffAnonymizer class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiffanonymizer.h"

#include <mne/base/base.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEANONYMIZE;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::int64_t kUsecsPerSec = 1'000'000;
constexpr std::int64_t kUsecsPerDay = 86'400 * kUsecsPerSec;
constexpr std::int64_t kJulianDayOfEpoch = 2440588; // Julian day of 1970-01-01

// The placeholder MNE-Python writes for a date it does not know (DATE_NONE): 0 s and 2^31 - 1 us
constexpr std::int32_t kDateNoneSecs = 0;
constexpr std::int32_t kDateNoneUsecs = 2147483647;

// The Julian days of 0001-01-01 and 9999-12-31, the dates MNE-Python reads a birthday as
constexpr std::int64_t kFirstJulianDay = 1721426;
constexpr std::int64_t kLastJulianDay = 5373484;

// QDate's range is much wider than year_month_day's; dates outside it are not shown, as QDate would show them oddly
constexpr std::int64_t kMaxShownDays = 11'000'000;

// FIFF_ORIG_FILE_GUID of the helium info block (FIFFB_HELIUM), which mne/fiff does not name
constexpr mne::fiff_int_t kFiffOrigFileGuid = 158;

// The size of a tag's header: kind, type, size and next
constexpr std::uint64_t kTagHeaderBytes = 16;

std::int64_t floor_div(std::int64_t value, std::int64_t divisor)
{
    const std::int64_t quotient = value / divisor;
    return (value % divisor != 0 && (value < 0) != (divisor < 0)) ? quotient - 1 : quotient;
}

// The first value of @p tag if it holds values of the FIFF data type @p type
template<typename T>
std::optional<T> firstValue(const mne::FIFFTag& tag, mne::fiff_int_t type)
{
    if (tag.is_matrix() || tag.data_type() != type || tag.size() < sizeof(T)) {
        return std::nullopt;
    }
    T value{};
    std::memcpy(&value, tag.data(), sizeof(T));
    return value;
}

// The values of @p tag if it holds values of the FIFF data type @p type
template<typename T>
std::vector<T> values(const mne::FIFFTag& tag, mne::fiff_int_t type)
{
    if (tag.is_matrix() || tag.data_type() != type) {
        return {};
    }
    std::vector<T> found(tag.size() / sizeof(T));
    std::memcpy(found.data(), tag.data(), found.size() * sizeof(T));
    return found;
}

// A tag whose data type does not fit its kind cannot be read; it is copied unchanged
void warnUnexpectedType(const mne::FIFFTag& tag)
{
    mne::Log::warning("Tag {} has the unexpected data type {}; it is copied unchanged.", tag.kind, tag.data_type());
}

// The kinds censorTag() may change and reports, all but the MRI pixel data it only warns about
bool isReportedKind(mne::fiff_int_t kind)
{
    switch (kind) {
        case FIFF_FILE_ID:
        case FIFF_BLOCK_ID:
        case FIFF_PARENT_FILE_ID:
        case FIFF_PARENT_BLOCK_ID:
        case FIFF_REF_FILE_ID:
        case FIFF_REF_BLOCK_ID:
        case FIFF_REF_FILE_NAME:
        case FIFF_MEAS_DATE:
        case FIFF_COMMENT:
        case FIFF_EXPERIMENTER:
        case FIFF_SUBJ_ID:
        case FIFF_SUBJ_FIRST_NAME:
        case FIFF_SUBJ_MIDDLE_NAME:
        case FIFF_SUBJ_LAST_NAME:
        case FIFF_SUBJ_BIRTH_DAY:
        case FIFF_SUBJ_SEX:
        case FIFF_SUBJ_HAND:
        case FIFF_SUBJ_WEIGHT:
        case FIFF_SUBJ_HEIGHT:
        case FIFF_SUBJ_COMMENT:
        case FIFF_SUBJ_HIS_ID:
        case FIFF_PROJ_ID:
        case FIFF_PROJ_NAME:
        case FIFF_PROJ_AIM:
        case FIFF_PROJ_PERSONS:
        case FIFF_PROJ_COMMENT:
        case FIFF_DEVICE_SERIAL:
        case FIFF_DEVICE_SITE:
        case kFiffOrigFileGuid:
        case FIFF_MNE_ENV_WORKING_DIR:
        case FIFF_MNE_ENV_COMMAND_LINE:
        case FIFF_MNE_FILE_NAME:
        case FIFF_UTC_OFFSET:
            return true;
        default:
            return false;
    }
}

template<typename Function, typename... Args>
void notify(const Function& function, Args&&... args)
{
    if (function) {
        function(std::forward<Args>(args)...);
    }
}

// A date and time in UTC for the messages, e.g. 2000-01-01 00:00:00.000000 UTC; "none" for the placeholder
std::string formatUtcDateTime(std::int64_t secs, std::int64_t usecs)
{
    if (secs == kDateNoneSecs && usecs == kDateNoneUsecs) {
        return "none";
    }
    const std::int64_t total = secs * kUsecsPerSec + usecs;
    const std::chrono::sys_time<std::chrono::microseconds> time{std::chrono::microseconds{total}};
    return std::format("{:%Y-%m-%d %H:%M:%S} UTC", time);
}

// A date like QDate::toString("dd.MM.yyyy"); empty for a date QDate would hold invalid
std::string formatJulianDay(std::optional<std::int64_t> julianDay)
{
    if (!julianDay) {
        return {};
    }
    const std::int64_t days = *julianDay - kJulianDayOfEpoch;
    if (days < -kMaxShownDays || days > kMaxShownDays) {
        return {};
    }
    const std::chrono::year_month_day date{std::chrono::sys_days{std::chrono::days{days}}};
    return std::format("{:02}.{:02}.{:04}",
                       static_cast<unsigned>(date.day()),
                       static_cast<unsigned>(date.month()),
                       static_cast<int>(date.year()));
}

// UTF-8 with every byte that does not start a valid sequence replaced by U+FFFD, as QString::fromUtf8 decodes it
std::string sanitizedUtf8(std::string_view text)
{
    std::string result;
    result.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 0;
        std::uint32_t minimum = 0;
        if (lead < 0x80) {
            length = 1;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            minimum = 0x80;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            minimum = 0x800;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            minimum = 0x10000;
        }
        bool valid = length > 0 && i + length <= text.size();
        std::uint32_t codePoint = length == 1 ? lead : (lead & (0x7Fu >> length));
        for (std::size_t k = 1; valid && k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            valid = (next & 0xC0) == 0x80;
            codePoint = (codePoint << 6) | (next & 0x3Fu);
        }
        valid = valid && codePoint >= minimum && codePoint <= 0x10FFFF && (codePoint < 0xD800 || codePoint > 0xDFFF);
        if (valid) {
            result.append(text.substr(i, length));
            i += length;
        } else {
            result.append("\xEF\xBF\xBD");
            ++i;
        }
    }
    return result;
}

std::filesystem::path absolutePath(const std::string& utf8)
{
    std::error_code error;
    const std::filesystem::path path = std::filesystem::absolute(mne::path_from_utf8(utf8), error);
    return path.lexically_normal();
}

// The file name of a reference to another file, which may be written with a folder
std::string referencedName(std::string_view file)
{
    const std::size_t slash = file.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? file : file.substr(slash + 1));
}

// A big-endian 32-bit integer
std::int32_t bigEndianInt(const std::byte* bytes)
{
    std::uint32_t value = 0;
    for (int k = 0; k < 4; ++k) {
        value = (value << 8) | static_cast<std::uint32_t>(bytes[k]);
    }
    return static_cast<std::int32_t>(value);
}

// A big-endian 64-bit IEEE double
double bigEndianDouble(const std::byte* bytes)
{
    std::uint64_t value = 0;
    for (int k = 0; k < 8; ++k) {
        value = (value << 8) | static_cast<std::uint64_t>(bytes[k]);
    }
    double result = 0.0;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

// A date of the outline, [secs, usecs] as integers or doubles, in microseconds; none for the placeholder
std::optional<std::int64_t> outlineDate(std::int32_t type, const std::vector<std::byte>& data)
{
    std::int64_t secs = 0;
    std::int64_t usecs = 0;
    if (type == FIFFT_INT && data.size() >= 4) {
        secs = bigEndianInt(data.data());
        usecs = data.size() >= 8 ? bigEndianInt(data.data() + 4) : 0;
    } else if (type == FIFFT_DOUBLE && data.size() >= 8) {
        secs = static_cast<std::int64_t>(std::floor(bigEndianDouble(data.data())));
        usecs = data.size() >= 16 ? std::llround(bigEndianDouble(data.data() + 8)) : 0;
    } else {
        return std::nullopt;
    }
    if (secs == kDateNoneSecs && usecs == kDateNoneUsecs) {
        return std::nullopt;
    }
    return secs * kUsecsPerSec + usecs;
}

// The date of an ID struct (version, machid[2], secs, usecs), in microseconds; none for the placeholder
std::optional<std::int64_t> outlineIdDate(std::int32_t type, const std::vector<std::byte>& data)
{
    if (type != FIFFT_ID_STRUCT || data.size() < 20) {
        return std::nullopt;
    }
    const std::int64_t secs = bigEndianInt(data.data() + 12);
    const std::int64_t usecs = bigEndianInt(data.data() + 16);
    if (secs == kDateNoneSecs && usecs == kDateNoneUsecs) {
        return std::nullopt;
    }
    return secs * kUsecsPerSec + usecs;
}

/** The IDs MNE-Python's read_meas_info chooses the measurement ID from, in the order it prefers them. */
struct OutlineIds
{
    std::optional<std::optional<std::int64_t>> measInfoParent; // FIFF_PARENT_BLOCK_ID of the measurement info
    std::optional<std::optional<std::int64_t>> measInfoId;     // FIFF_BLOCK_ID of the measurement info
    std::optional<std::optional<std::int64_t>> measId;         // FIFF_BLOCK_ID of the measurement
    std::optional<std::optional<std::int64_t>> measParent;     // FIFF_PARENT_BLOCK_ID of the measurement
    std::optional<std::optional<std::int64_t>> fileId;         // FIFF_FILE_ID at the top
};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

FiffOutline MNEANONYMIZE::read_fiff_outline(mne::ByteStream& stream)
{
    FiffOutline outline;
    const std::uint64_t size = stream.size();
    if (!stream.seek(0)) {
        return outline;
    }
    std::vector<std::int32_t> blocks;
    // The depth of the first measurement and its measurement info while they are read, else 0: their own tags count,
    // as in MNE-Python
    std::size_t measDepth = 0;
    std::size_t measInfoDepth = 0;
    bool measSeen = false;
    bool measInfoSeen = false;
    OutlineIds ids;
    std::optional<std::optional<std::int64_t>> measDate;
    FiffReference reference;
    std::uint64_t position = 0;
    // Each tag takes at least its header, so a list with more tags than that loops
    const std::uint64_t maxTags = size / kTagHeaderBytes + 1;
    for (std::uint64_t count = 0; count <= maxTags; ++count) {
        if (position >= size) {
            outline.ok = true;
            break;
        }
        std::array<std::byte, kTagHeaderBytes> header{};
        if (!stream.seek(position) || stream.read(header.data(), header.size()) != header.size()) {
            return outline;
        }
        const std::int32_t kind = bigEndianInt(header.data());
        const std::int32_t type = bigEndianInt(header.data() + 4);
        const std::int32_t tagSize = bigEndianInt(header.data() + 8);
        const std::int32_t next = bigEndianInt(header.data() + 12);
        const std::uint64_t dataStart = position + kTagHeaderBytes;
        if (tagSize < 0 || dataStart + static_cast<std::uint64_t>(tagSize) > size) {
            return outline;
        }
        const std::int32_t block = blocks.empty() ? -1 : blocks.back();
        const bool inFirstMeas = measDepth > 0 && blocks.size() == measDepth;
        const bool inFirstMeasInfo = measInfoDepth > 0 && blocks.size() == measInfoDepth;
        std::vector<std::byte> data;
        const bool needed = kind == FIFF_BLOCK_START || kind == FIFF_MEAS_DATE || kind == FIFF_FILE_ID || kind == FIFF_BLOCK_ID || kind == FIFF_PARENT_BLOCK_ID || (block == FIFFB_REF && (kind == FIFF_REF_ROLE || kind == FIFF_REF_FILE_NAME || kind == FIFF_REF_FILE_NUM));
        if (needed && tagSize > 0) {
            data.resize(static_cast<std::size_t>(tagSize));
            if (stream.read(data.data(), data.size()) != data.size()) {
                return outline;
            }
        }
        const auto firstInt = [&]() -> std::optional<std::int32_t> {
            return type == FIFFT_INT && data.size() >= 4 ? std::optional<std::int32_t>(bigEndianInt(data.data())) : std::nullopt;
        };
        switch (kind) {
            case FIFF_BLOCK_START: {
                const std::int32_t started = firstInt().value_or(-1);
                blocks.push_back(started);
                if (started == FIFFB_MEAS && !std::exchange(measSeen, true)) {
                    measDepth = blocks.size();
                }
                if (started == FIFFB_MEAS_INFO && !std::exchange(measInfoSeen, true)) {
                    measInfoDepth = blocks.size();
                }
                outline.measurement_info = outline.measurement_info || started == FIFFB_MEAS_INFO;
                if (started == FIFFB_REF) {
                    reference = FiffReference{};
                }
                break;
            }
            case FIFF_BLOCK_END:
                if (!blocks.empty()) {
                    if (blocks.back() == FIFFB_REF) {
                        outline.references.push_back(reference);
                    }
                    measDepth = blocks.size() == measDepth ? 0 : measDepth;
                    measInfoDepth = blocks.size() == measInfoDepth ? 0 : measInfoDepth;
                    blocks.pop_back();
                }
                break;
            case FIFF_FILE_ID:
                if (blocks.empty() && !ids.fileId) {
                    ids.fileId = outlineIdDate(type, data);
                }
                break;
            case FIFF_BLOCK_ID:
                if (block == FIFFB_MEAS_INFO && inFirstMeasInfo) {
                    ids.measInfoId = outlineIdDate(type, data);
                } else if (block == FIFFB_MEAS && inFirstMeas) {
                    ids.measId = outlineIdDate(type, data);
                }
                break;
            case FIFF_PARENT_BLOCK_ID:
                if (block == FIFFB_MEAS_INFO && inFirstMeasInfo) {
                    ids.measInfoParent = outlineIdDate(type, data);
                } else if (block == FIFFB_MEAS && inFirstMeas) {
                    ids.measParent = outlineIdDate(type, data);
                }
                break;
            case FIFF_MEAS_DATE:
                if (block == FIFFB_MEAS_INFO && inFirstMeasInfo) {
                    measDate = outlineDate(type, data);
                }
                break;
            case FIFF_REF_ROLE:
                reference.role = firstInt().value_or(0);
                break;
            case FIFF_REF_FILE_NUM:
                reference.number = firstInt().value_or(-1);
                break;
            case FIFF_REF_FILE_NAME:
                if (type == FIFFT_STRING) {
                    const auto* text = reinterpret_cast<const char*>(data.data());
                    reference.file.assign(text, static_cast<std::size_t>(std::find(text, text + data.size(), '\0') - text));
                }
                break;
            case FIFF_MRI_PIXEL_DATA:
                outline.mri = true;
                break;
            default:
                break;
        }
        if (next == FIFFV_NEXT_NONE) {
            outline.ok = true;
            break;
        }
        position = next > 0 ? static_cast<std::uint64_t>(next) : dataStart + static_cast<std::uint64_t>(tagSize);
    }
    // As MNE-Python's read_meas_info: the measurement date, else the time of the measurement ID
    if (outline.ok && outline.measurement_info) {
        if (measDate) {
            outline.measurement_date = *measDate;
        } else {
            for (const auto* id : {&ids.measInfoParent, &ids.measInfoId, &ids.measId, &ids.measParent, &ids.fileId}) {
                if (*id) {
                    outline.measurement_date = **id;
                    break;
                }
            }
        }
    }
    stream.seek(0);
    return outline;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FiffAnonymizer::FiffAnonymizer()
: m_pTag(mne::FIFFTag{})
, m_bFileInSet(false)
, m_bFileOutSet(false)
, m_bVerboseMode(false)
, m_dMaxValidFiffVerion(1.4) // FIFF 1.4 is what MNE-Python writes; the tags are copied alike
, m_sDefaultString("mne_anonymize")
, m_dMeasurementDate(std::chrono::year{2000} / 1 / 1)
, m_iMeasurementDateOffset(0)
, m_bUseMeasurementDateOffset(false)
, m_sSubjectHisId("0")
{
}

//=============================================================================================================

FiffAnonymizer::FiffAnonymizer(const FiffAnonymizer& obj)
: m_pTag(obj.m_pTag)
, m_blockTypeList(obj.m_blockTypeList)
, m_fFileIn(obj.m_fFileIn)
, m_fFileOut(obj.m_fFileOut)
, m_bFileInSet(obj.m_bFileInSet)
, m_bFileOutSet(obj.m_bFileOutSet)
, m_bVerboseMode(obj.m_bVerboseMode)
, m_bKeepHisId(obj.m_bKeepHisId)
, m_bKeepSex(obj.m_bKeepSex)
, m_bKeepHand(obj.m_bKeepHand)
, m_bKeepMNEEnvironment(obj.m_bKeepMNEEnvironment)
, m_dMaxValidFiffVerion(obj.m_dMaxValidFiffVerion)
, m_sDefaultString(obj.m_sDefaultString)
, m_dMeasurementDate(obj.m_dMeasurementDate)
, m_iMeasurementDateOffset(obj.m_iMeasurementDateOffset)
, m_bUseMeasurementDateOffset(obj.m_bUseMeasurementDateOffset)
, m_sSubjectHisId(obj.m_sSubjectHisId)
, m_sSourceSpaceSubject(obj.m_sSourceSpaceSubject)
, m_referencedFileNames(obj.m_referencedFileNames)
{
}

//=============================================================================================================

FiffAnonymizer::FiffAnonymizer(FiffAnonymizer&& obj) noexcept
: m_pTag(std::move(obj.m_pTag))
, m_blockTypeList(std::move(obj.m_blockTypeList))
, m_fFileIn(std::move(obj.m_fFileIn))
, m_fFileOut(std::move(obj.m_fFileOut))
, m_bFileInSet(obj.m_bFileInSet)
, m_bFileOutSet(obj.m_bFileOutSet)
, m_bVerboseMode(obj.m_bVerboseMode)
, m_bKeepHisId(obj.m_bKeepHisId)
, m_bKeepSex(obj.m_bKeepSex)
, m_bKeepHand(obj.m_bKeepHand)
, m_bKeepMNEEnvironment(obj.m_bKeepMNEEnvironment)
, m_dMaxValidFiffVerion(obj.m_dMaxValidFiffVerion)
, m_sDefaultString(std::move(obj.m_sDefaultString))
, m_dMeasurementDate(obj.m_dMeasurementDate)
, m_iMeasurementDateOffset(obj.m_iMeasurementDateOffset)
, m_bUseMeasurementDateOffset(obj.m_bUseMeasurementDateOffset)
, m_sSubjectHisId(std::move(obj.m_sSubjectHisId))
, m_sSourceSpaceSubject(std::move(obj.m_sSourceSpaceSubject))
, m_referencedFileNames(std::move(obj.m_referencedFileNames))
{
}

//=============================================================================================================

int FiffAnonymizer::anonymizeFile()
{
    if (!m_bFileInSet && !m_inBytes) {
        mne::Log::critical("Input file has not been specified.");
        return 1;
    }

    if (!m_bFileOutSet && !m_outBytes) {
        mne::Log::critical("Output file has not been specified.");
        return 1;
    }

    printIfVerbose("Max. Valid Fiff version: " + mne::format_number(m_dMaxValidFiffVerion, 'g', 6));
    printIfVerbose(std::string("Build date and time: ") + mne::build_date_time());
    printIfVerbose(" ");

    if (openInOutStreams()) {
        return 1;
    }

    printIfVerbose("Reading info in the file.");
    m_blockTypeList.clear();
    m_bReadFailed = false;
    m_bMriFound = false;
    processHeaderTags();

    while (!m_bReadFailed && (m_pTag->next != -1) && (!m_pInStream->byte_stream().at_end())) {
        readTag();
        if (m_bReadFailed) {
            break;
        }
        censorAndReportTag();
        if (!m_bDropTag) {
            writeTag();
        }
    }

    closeInOutStreams();

    if (m_bReadFailed) {
        mne::Log::critical("The input file is no FIFF file or ends within a tag.");
        return 1;
    }

    notify(m_callbacks.outFileReady);

    return 0;
}

//=============================================================================================================

void FiffAnonymizer::setCallbacks(FiffAnonymizerCallbacks callbacks)
{
    m_callbacks = std::move(callbacks);
}

//=============================================================================================================

bool FiffAnonymizer::prepareDates(const FiffOutline& outline)
{
    // As MNE-Python's anonymize_info, in UTC: the file written does not depend on the time zone of the computer
    m_bHasMeasurementDate = outline.measurement_date.has_value();
    m_iShiftUsecs = 0;
    if (!m_bHasMeasurementDate) {
        if (outline.measurement_info) {
            printIfVerbose("The file has no measurement date: every date is replaced by the placeholder and the birthday is removed.");
        }
        return true;
    }
    if (m_bUseMeasurementDateOffset) {
        m_iShiftUsecs = static_cast<std::int64_t>(m_iMeasurementDateOffset) * kUsecsPerDay;
    } else if (!m_dMeasurementDate.ok()) {
        mne::Log::critical("The measurement date to write names no day.");
        return false;
    } else {
        const std::int64_t target = std::chrono::sys_days{m_dMeasurementDate}.time_since_epoch().count() * kUsecsPerDay;
        m_iShiftUsecs = *outline.measurement_date - target;
    }
    const std::int64_t shiftedSecs = floor_div(*outline.measurement_date - m_iShiftUsecs, kUsecsPerSec);
    if (shiftedSecs < std::numeric_limits<std::int32_t>::min() || shiftedSecs > std::numeric_limits<std::int32_t>::max()) {
        mne::Log::critical("The measurement date {} shifted by {} days leaves the dates a FIFF file can hold (1901 to 2038).",
                           formatUtcDateTime(floor_div(*outline.measurement_date, kUsecsPerSec), *outline.measurement_date - floor_div(*outline.measurement_date, kUsecsPerSec) * kUsecsPerSec),
                           static_cast<double>(m_iShiftUsecs) / static_cast<double>(kUsecsPerDay));
        return false;
    }
    return true;
}

//=============================================================================================================

std::pair<std::int32_t, std::int32_t> FiffAnonymizer::shiftedDate(std::int64_t secs, std::int64_t usecs) const
{
    if ((secs == kDateNoneSecs && usecs == kDateNoneUsecs) || !m_bHasMeasurementDate) {
        return {kDateNoneSecs, kDateNoneUsecs};
    }
    const std::int64_t shifted = secs * kUsecsPerSec + usecs - m_iShiftUsecs;
    const std::int64_t shiftedSecs = floor_div(shifted, kUsecsPerSec);
    if (shiftedSecs < std::numeric_limits<std::int32_t>::min() || shiftedSecs > std::numeric_limits<std::int32_t>::max()) {
        // A date that cannot be shifted is not kept
        mne::Log::warning("The date {} shifted leaves the dates a FIFF file can hold; it is written as unknown.", formatUtcDateTime(secs, usecs));
        return {kDateNoneSecs, kDateNoneUsecs};
    }
    return {static_cast<std::int32_t>(shiftedSecs), static_cast<std::int32_t>(shifted - shiftedSecs * kUsecsPerSec)};
}

//=============================================================================================================

bool FiffAnonymizer::censorTag()
{
    const std::int32_t block = m_blockTypeList.empty() ? -1 : m_blockTypeList.back();
    switch (m_pTag->kind) {
        //all these 'kinds' of tags contain a fileID struct, which contains info related to
        //measurement date
        case FIFF_FILE_ID:
        case FIFF_BLOCK_ID:
        case FIFF_PARENT_FILE_ID:
        case FIFF_PARENT_BLOCK_ID:
        case FIFF_REF_FILE_ID:
        case FIFF_REF_BLOCK_ID: {
            if (m_pTag->data_type() != FIFFT_ID_STRUCT || m_pTag->size() < 5 * sizeof(mne::fiff_int_t)) {
                warnUnexpectedType(*m_pTag);
                return false;
            }
            const mne::FIFFId inId = m_pTag->to_fiff_id();
            const auto [outSecs, outUsecs] = shiftedDate(inId.time.secs, inId.time.usecs);
            const std::array<mne::fiff_int_t, 5> outData{inId.version, 0, 0, outSecs, outUsecs};
            m_pTag->resize(outData.size() * sizeof(mne::fiff_int_t));
            std::memcpy(m_pTag->data(), outData.data(), outData.size() * sizeof(mne::fiff_int_t));
            printIfVerbose("ID: MAC address " + inId.toMachidString() + " -> 00:00:00:00:00:00:00:00, date " + formatUtcDateTime(inId.time.secs, inId.time.usecs) + " -> " + formatUtcDateTime(outSecs, outUsecs));
            return true;
        }
        case FIFF_MEAS_DATE: {
            // [secs, usecs] as integers; MNE-Python writes the orig_time of its annotations as two doubles
            std::vector<std::int32_t> ints = values<std::int32_t>(*m_pTag, FIFFT_INT);
            std::vector<double> doubles = values<double>(*m_pTag, FIFFT_DOUBLE);
            if (ints.empty() && doubles.empty()) {
                warnUnexpectedType(*m_pTag);
                return false;
            }
            std::int64_t inSecs = 0;
            std::int64_t inUsecs = 0;
            if (!ints.empty()) {
                inSecs = ints[0];
                inUsecs = ints.size() > 1 ? ints[1] : 0;
            } else {
                inSecs = static_cast<std::int64_t>(std::floor(doubles[0]));
                inUsecs = doubles.size() > 1 ? std::llround(doubles[1]) : std::llround((doubles[0] - std::floor(doubles[0])) * static_cast<double>(kUsecsPerSec));
            }
            const auto [outSecs, outUsecs] = shiftedDate(inSecs, inUsecs);
            if (!ints.empty()) {
                ints[0] = outSecs;
                if (ints.size() > 1) {
                    ints[1] = outUsecs;
                }
                std::memcpy(m_pTag->data(), ints.data(), ints.size() * sizeof(std::int32_t));
            } else {
                doubles[0] = static_cast<double>(outSecs) + (doubles.size() > 1 ? 0.0 : static_cast<double>(outUsecs) / static_cast<double>(kUsecsPerSec));
                if (doubles.size() > 1) {
                    doubles[1] = static_cast<double>(outUsecs);
                }
                std::memcpy(m_pTag->data(), doubles.data(), doubles.size() * sizeof(double));
            }
            printIfVerbose("Date changed: " + formatUtcDateTime(inSecs, inUsecs) + " -> " + formatUtcDateTime(outSecs, outUsecs));
            return true;
        }
        case FIFF_SUBJ_BIRTH_DAY: {
            const std::optional<std::int32_t> in = firstValue<std::int32_t>(*m_pTag, FIFFT_JULIAN);
            if (!in) {
                warnUnexpectedType(*m_pTag);
                return false;
            }
            // As MNE-Python: shifted by the whole days of the time span, so the age is kept; without a measurement
            // date, or as a date MNE-Python cannot read, it is removed
            if (!m_bHasMeasurementDate || *in < kFirstJulianDay || *in > kLastJulianDay) {
                dropTag("Subject birthday");
                return true;
            }
            const std::int64_t out = *in - floor_div(m_iShiftUsecs, kUsecsPerDay);
            if (out < kFirstJulianDay || out > kLastJulianDay) {
                dropTag("Subject birthday");
                return true;
            }
            const auto outBirthday = static_cast<std::int32_t>(out);
            std::memcpy(m_pTag->data(), &outBirthday, sizeof(outBirthday));
            printIfVerbose("Subject birthday changed: " + formatJulianDay(*in) + " -> " + formatJulianDay(out));
            return true;
        }
        case FIFF_COMMENT:
            // The description of the measurement; other comments name e.g. the conditions of evoked responses
            if (block == FIFFB_MEAS_INFO) {
                replaceText("Description of the measurement", kDescription);
                return true;
            }
            return false;
        case FIFF_EXPERIMENTER:
            replaceText("Experimenter", m_sDefaultString);
            return true;
        case FIFF_SUBJ_ID:
        case FIFF_SUBJ_SEX:
        case FIFF_PROJ_ID: {
            const std::optional<std::int32_t> in = firstValue<std::int32_t>(*m_pTag, FIFFT_INT);
            if (!in) {
                warnUnexpectedType(*m_pTag);
                return false;
            }
            if (m_pTag->kind == FIFF_SUBJ_SEX && m_bKeepSex) {
                return true;
            }
            // 0: the subject ID and project ID MNE-Python writes, and unknown sex
            const std::int32_t out = 0;
            std::memcpy(m_pTag->data(), &out, sizeof(out));
            const char* const field = m_pTag->kind == FIFF_SUBJ_ID ? "Subject ID" : (m_pTag->kind == FIFF_SUBJ_SEX ? "Subject sex" : "Project ID");
            printIfVerbose(std::format("{} changed: {} -> {}", field, *in, out));
            return true;
        }
        case FIFF_SUBJ_HAND:
            // MNE-Python has no value for an unknown handedness: it leaves it out
            if (!m_bKeepHand) {
                dropTag("Subject handedness");
            }
            return true;
        case FIFF_SUBJ_WEIGHT:
        case FIFF_SUBJ_HEIGHT: {
            const std::optional<float> in = firstValue<float>(*m_pTag, FIFFT_FLOAT);
            if (!in) {
                warnUnexpectedType(*m_pTag);
                return false;
            }
            const float out = 0.0F;
            std::memcpy(m_pTag->data(), &out, sizeof(out));
            printIfVerbose(std::string(m_pTag->kind == FIFF_SUBJ_WEIGHT ? "Subject weight" : "Subject height") + " changed: " + mne::format_number(static_cast<double>(*in), 'g', 6) + " -> 0");
            return true;
        }
        case FIFF_SUBJ_FIRST_NAME:
            replaceText("Subject first name", m_sDefaultString);
            return true;
        case FIFF_SUBJ_MIDDLE_NAME:
            replaceText("Subject middle name", m_sDefaultString);
            return true;
        case FIFF_SUBJ_LAST_NAME:
            replaceText("Subject last name", m_sDefaultString);
            return true;
        case FIFF_SUBJ_COMMENT:
            replaceText("Subject comment", m_sDefaultString);
            return true;
        case FIFF_SUBJ_HIS_ID:
            // In a source space it names the subject's folder of the FreeSurfer subjects directory
            if (inBlock(FIFFB_MNE_SOURCE_SPACE)) {
                if (!m_sSourceSpaceSubject.empty()) {
                    replaceText("FreeSurfer subject of the source space", m_sSourceSpaceSubject);
                }
                return true;
            }
            if (!m_bKeepHisId) {
                replaceText("Subject hospital ID", m_sSubjectHisId);
            }
            return true;
        case FIFF_PROJ_NAME:
            replaceText("Project name", m_sDefaultString);
            return true;
        case FIFF_PROJ_AIM:
            replaceText("Project aim", m_sDefaultString);
            return true;
        case FIFF_PROJ_PERSONS:
            replaceText("Project persons", m_sDefaultString);
            return true;
        case FIFF_PROJ_COMMENT:
            replaceText("Project comment", m_sDefaultString);
            return true;
        case FIFF_DEVICE_SERIAL:
            // As MNE-Python's anonymize_info: the device's serial number and site and the helium info's file GUID
            replaceText("Device serial number", m_sDefaultString);
            return true;
        case FIFF_DEVICE_SITE:
            replaceText("Device site", m_sDefaultString);
            return true;
        case kFiffOrigFileGuid:
            replaceText("Original file GUID", m_sDefaultString);
            return true;
        case FIFF_UTC_OFFSET:
            // As MNE-Python's anonymize_info: the UTC offset tells where the measurement was made; it is not written
            dropTag("UTC offset");
            return true;
        case FIFF_REF_FILE_NAME: {
            // The other parts of a split recording, by the names they are written with
            // MNE-Python's Raw.save writes the previous part with its folder, which may name the person or the study:
            // only the file name is kept, which is all MNE-Python reads (in the folder of the part that refers to it)
            const std::string name = referencedName(tagText());
            const auto found = m_referencedFileNames.find(name);
            if (found != m_referencedFileNames.end()) {
                replaceText("Referenced file", found->second);
            } else {
                mne::Log::warning("The file refers to {}, which is not anonymized with it; the reference keeps only its file name.", name);
                replaceText("Referenced file", name);
            }
            return true;
        }
        case FIFF_MRI_PIXEL_DATA:
            // Once per file, not per slice
            if (!std::exchange(m_bMriFound, true)) {
                mne::Log::warning("The input file contains MRI data, from which a subject's face can be reconstructed; MNE Anonymize does not anonymize it.");
                notify(m_callbacks.mriDataFoundInFile, true);
            }
            return false;
        case FIFF_MNE_ENV_WORKING_DIR:
            if (!m_bKeepMNEEnvironment) {
                replaceText("MNE working directory", m_sDefaultString);
            }
            return true;
        case FIFF_MNE_ENV_COMMAND_LINE:
            if (!m_bKeepMNEEnvironment) {
                replaceText("MNE command line", m_sDefaultString);
            }
            return true;
        case FIFF_MNE_FILE_NAME:
            // The measurement and MRI files a forward or inverse solution was computed from; the MRI volume of a
            // volume source space belongs to the FreeSurfer subject and stays
            if ((block == FIFFB_MNE_PARENT_MEAS_FILE || block == FIFFB_MNE_PARENT_MRI_FILE) && !inBlock(FIFFB_MNE_SOURCE_SPACE)) {
                if (!m_bKeepMNEEnvironment) {
                    replaceText("File the solution was computed from", m_sDefaultString);
                }
                return true;
            }
            return false;
        default:
            return false;
    }
}

//=============================================================================================================

void FiffAnonymizer::censorAndReportTag()
{
    if (!m_callbacks.censoredTag || !isReportedKind(m_pTag->kind)) {
        censorTag();
        return;
    }
    const mne::FIFFTag before = *m_pTag;
    if (censorTag()) {
        m_callbacks.censoredTag(m_blockTypeList.empty() ? -1 : m_blockTypeList.back(), before, m_bDropTag ? nullptr : &*m_pTag);
    }
}

//=============================================================================================================

void FiffAnonymizer::replaceText(const char* field, const std::string& text)
{
    const std::string before = tagText();
    setTagText(text);
    printIfVerbose(std::string(field) + " changed: " + before + " -> " + text);
}

//=============================================================================================================

void FiffAnonymizer::dropTag(const char* field)
{
    m_bDropTag = true;
    printIfVerbose(std::string(field) + " removed.");
}

//=============================================================================================================

bool FiffAnonymizer::inBlock(std::int32_t type) const
{
    return std::ranges::find(m_blockTypeList, type) != m_blockTypeList.end();
}

//=============================================================================================================

void FiffAnonymizer::readTag()
{
    m_bDropTag = false;
    m_pTag = m_pInStream->read_tag(-1);
    if (!m_pTag) {
        // No FIFF file, or one that ends within a tag: nothing more is read
        m_bReadFailed = true;
        m_pTag = mne::FIFFTag{};
        m_pTag->next = -1;
        return;
    }
    updateBlockTypeList();
}

//=============================================================================================================

void FiffAnonymizer::writeTag()
{
    //make output tag list linear
    if (m_pTag->next > 0) {
        m_pTag->next = FIFFV_NEXT_SEQ;
    }

    m_pOutStream->write_tag(*m_pTag, -1);
}

//=============================================================================================================

void FiffAnonymizer::processHeaderTags()
{
    readTag();
    if (m_bReadFailed) {
        return;
    }

    if (checkValidFiffFormatVersion()) {
        printIfVerbose("Input file compatible with this version.");
    } else {
        mne::Log::critical("This file may not be compatible with this application. First tag is not a valid ID tag.");
    }

    censorAndReportTag();
    writeTag();

    // pointer to tag directory
    readTag();
    if (m_bReadFailed) {
        return;
    }

    if (m_pTag->kind != FIFF_DIR_POINTER) {
        mne::Log::critical("This file may not be compatible with this application. Second tag is not a valid Tag directory pointer tag.");
    }
    int32_t newTagDirLoc(-1);
    memcpy(m_pTag->data(), &newTagDirLoc, sizeof(int32_t));

    censorAndReportTag();
    writeTag();

    //free list
    readTag();
    if (m_bReadFailed) {
        return;
    }

    if ((m_pTag->kind == FIFF_FREE_LIST) && (*m_pTag->to_int() > 0)) {
        mne::Log::warning("This file contains a Free List of tags. It will not be copied to the output file.");
    } else {
        // output this tag, whatever kind it is, to the oupput file.
        censorAndReportTag();
        if (!m_bDropTag) {
            writeTag();
        }
    }
}

//=============================================================================================================

void FiffAnonymizer::updateBlockTypeList()
{
    if (m_pTag->kind == FIFF_BLOCK_START) {
        m_blockTypeList.push_back(*m_pTag->to_int());
    }

    if (m_pTag->kind == FIFF_BLOCK_END && !m_blockTypeList.empty()) {
        m_blockTypeList.pop_back();
    }
}

//=============================================================================================================

bool FiffAnonymizer::checkValidFiffFormatVersion()
{
    if (m_pTag->kind == FIFF_FILE_ID) {
        mne::FIFFId fileId = m_pTag->to_fiff_id();
        int inMayorVersion = static_cast<int>((static_cast<uint32_t>(fileId.version) & 0xFFFF0000) >> 16);
        int inMinorVersion = static_cast<int>(static_cast<uint32_t>(fileId.version) & 0x0000FFFF);
        double inVersion = inMayorVersion + inMinorVersion / 10.0;
        notify(m_callbacks.readingIdFileVersion, inVersion);

        if (inVersion > m_dMaxValidFiffVerion) {
            return false;
        }
        return true;
    }
    return false;
}

//=============================================================================================================

int FiffAnonymizer::setInFile(const std::string& sFileIn)
{
    m_fFileIn = absolutePath(sFileIn);
    m_bFileInSet = true;
    return 0;
}

//=============================================================================================================

std::string FiffAnonymizer::getFileNameIn() const
{
    return mne::utf8_from_path(m_fFileIn);
}

//=============================================================================================================

int FiffAnonymizer::setOutFile(const std::string& sFileOut)
{
    const std::filesystem::path fileOut = absolutePath(sFileOut);
    if (fileOut == m_fFileIn) {
        mne::Log::warning("Both input and output file names are the same.");
        return 1;
    } else {
        m_fFileOut = fileOut;
    }
    m_bFileOutSet = true;
    return 0;
}

//=============================================================================================================

std::string FiffAnonymizer::getFileNameOut() const
{
    return mne::utf8_from_path(m_fFileOut);
}

//=============================================================================================================

void FiffAnonymizer::setVerboseMode(bool bFlag)
{
    m_bVerboseMode = bFlag;
}

//=============================================================================================================

bool FiffAnonymizer::getVerboseMode() const
{
    return m_bVerboseMode;
}

//=============================================================================================================

void FiffAnonymizer::setKeepMNEEnvironment(bool keep)
{
    m_bKeepMNEEnvironment = keep;
}

//=============================================================================================================

bool FiffAnonymizer::getKeepMNEEnvironment() const
{
    return m_bKeepMNEEnvironment;
}

//=============================================================================================================

void FiffAnonymizer::setKeepHisId(bool keep)
{
    m_bKeepHisId = keep;
}

//=============================================================================================================

bool FiffAnonymizer::getKeepHisId() const
{
    return m_bKeepHisId;
}

//=============================================================================================================

void FiffAnonymizer::setKeepSex(bool keep)
{
    m_bKeepSex = keep;
}

//=============================================================================================================

bool FiffAnonymizer::getKeepSex() const
{
    return m_bKeepSex;
}

//=============================================================================================================

void FiffAnonymizer::setKeepHand(bool keep)
{
    m_bKeepHand = keep;
}

//=============================================================================================================

bool FiffAnonymizer::getKeepHand() const
{
    return m_bKeepHand;
}

//=============================================================================================================

void FiffAnonymizer::setMeasurementDate(const std::chrono::year_month_day& d)
{
    m_dMeasurementDate = d;
}

//=============================================================================================================

std::chrono::year_month_day FiffAnonymizer::getMeasurementDate() const
{
    return m_dMeasurementDate;
}

//=============================================================================================================

void FiffAnonymizer::setMeasurementDateOffset(const int iMeasDayOffset)
{
    m_iMeasurementDateOffset = iMeasDayOffset;
}

//=============================================================================================================

void FiffAnonymizer::setUseMeasurementDateOffset(bool b)
{
    m_bUseMeasurementDateOffset = b;
}

//=============================================================================================================

void FiffAnonymizer::setSubjectHisId(const std::string& sSubjectHisId)
{
    m_sSubjectHisId = sSubjectHisId;
}

//=============================================================================================================

void FiffAnonymizer::setSourceSpaceSubject(const std::string& subject)
{
    m_sSourceSpaceSubject = subject;
}

//=============================================================================================================

std::string FiffAnonymizer::getSourceSpaceSubject() const
{
    return m_sSourceSpaceSubject;
}

//=============================================================================================================

void FiffAnonymizer::setReferencedFileNames(std::map<std::string, std::string> names)
{
    m_referencedFileNames = std::move(names);
}

//=============================================================================================================

void FiffAnonymizer::setInStream(std::unique_ptr<mne::ByteStream> stream, const std::string& name)
{
    m_inBytes = std::move(stream);
    m_sInName = name;
}

//=============================================================================================================

void FiffAnonymizer::setOutStream(std::unique_ptr<mne::ByteStream> stream, const std::string& name)
{
    m_outBytes = std::move(stream);
    m_sOutName = name;
}

//=============================================================================================================

int FiffAnonymizer::openInOutStreams()
{
    const std::string fileIn = m_inBytes ? m_sInName : getFileNameIn();
    std::unique_ptr<mne::ByteStream> in = m_inBytes ? std::move(m_inBytes) : mne::FileByteStream::open(m_fFileIn, mne::FileByteStream::Mode::Read);
    if (!in) {
        mne::Log::critical("Problem opening the input file: {}", fileIn);
        return 1;
    }
    printIfVerbose("Input file opened correctly: " + fileIn);

    // The date every other date is shifted with comes after the first tags: the outline is read before a tag is written
    const FiffOutline outline = read_fiff_outline(*in);
    if (!outline.ok) {
        mne::Log::critical("The input file is no FIFF file, ends within a tag or its tags form a loop: {}", fileIn);
        in->close();
        return 1;
    }
    if (!prepareDates(outline)) {
        in->close();
        return 1;
    }
    m_pInStream = std::make_unique<mne::FIFFStream>(std::move(in), fileIn);

    const std::string fileOut = m_outBytes ? m_sOutName : getFileNameOut();
    std::unique_ptr<mne::ByteStream> out = m_outBytes ? std::move(m_outBytes) : mne::FileByteStream::open(m_fFileOut, mne::FileByteStream::Mode::Write);
    if (!out) {
        mne::Log::critical("Problem opening the output file: {}", fileOut);
        m_pInStream->close();
        return 1;
    }
    printIfVerbose("Output file opened correctly: " + fileOut);
    m_pOutStream = std::make_unique<mne::FIFFStream>(std::move(out), fileOut);
    return 0;
}

//=============================================================================================================

int FiffAnonymizer::closeInOutStreams()
{
    if (m_pInStream->close()) {
        printIfVerbose("Input file closed.");
    } else {
        mne::Log::critical("Problem closing the input file: {}", getFileNameIn());
        return 1;
    }

    if (m_pOutStream->close()) {
        printIfVerbose("Output file closed.");
    } else {
        mne::Log::critical("Problem closing the output file: {}", getFileNameOut());
        return 1;
    }

    return 0;
}

//=============================================================================================================

std::string FiffAnonymizer::getSubjectHisID() const
{
    return m_sSubjectHisId;
}

//=============================================================================================================

int FiffAnonymizer::getMeasurementDayOffset() const
{
    return m_iMeasurementDateOffset;
}

//=============================================================================================================

bool FiffAnonymizer::getUseMeasurementDayOffset() const
{
    return m_bUseMeasurementDateOffset;
}

//=============================================================================================================

bool FiffAnonymizer::isFileInSet() const
{
    return m_bFileInSet;
}

//=============================================================================================================

bool FiffAnonymizer::isFileOutSet() const
{
    return m_bFileOutSet;
}

//=============================================================================================================

std::string FiffAnonymizer::tagText() const
{
    const auto* text = reinterpret_cast<const char*>(m_pTag->data());
    return sanitizedUtf8(std::string_view(text, static_cast<std::size_t>(std::find(text, text + m_pTag->size(), '\0') - text)));
}

//=============================================================================================================

void FiffAnonymizer::setTagText(const std::string& text)
{
    m_pTag->resize(text.size());
    std::memcpy(m_pTag->data(), text.data(), text.size());
}

//=============================================================================================================

void FiffAnonymizer::printIfVerbose(const std::string& str) const
{
    if (m_bVerboseMode) {
        mne::Log::info("{}", str);
    }
}
