//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     fiff_raw_io.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing raw data in FIFF files: read_raw_fif(), write_raw_fif() and FIFFRawSource.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_raw_io.h"

#include "fiff_dir_node.h"
#include "fiff_raw_directory_p.h"
#include "fiff_constants.h"
#include "fiff_stream.h"
#include "fiff_tag.h"
#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/annotations.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <cstdlib>
#include <format>
#include <memory>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * The annotations of a raw FIFF file as mne.io.read_raw_fif sets them (Raw.set_annotations): onsets in acquisition
 * time (the first sample at first_samp / sfreq), moved from the time origin of the annotations to the measurement
 * date and cropped to the data; a file without a measurement date stores them in acquisition time already.
 */
mne::Annotations annotations_of_raw(FIFFStream& stream, const Raw& raw)
{
    mne::Annotations stored;
    fiff_int_t origTime[2] = {-1, 0};
    if (!stream.read_annotations(stream.dirtree(), stored, origTime) || stored.empty()) {
        return {};
    }
    const double sfreq = static_cast<double>(raw.info.sfreq);
    const double firstTime = static_cast<double>(raw.first_samp) / sfreq;
    const double end = static_cast<double>(raw.last_samp - raw.first_samp) / sfreq + 1.0 / sfreq;
    // mne's DATE_NONE marks a recording without measurement date
    const bool measDate = !(raw.info.meas_date[0] == 0 && raw.info.meas_date[1] == 2147483647);
    double shift = 0.0;
    if (measDate && origTime[0] != -1) {
        shift = static_cast<double>(raw.info.meas_date[0] - origTime[0]) + 1e-6 * static_cast<double>(raw.info.meas_date[1] - origTime[1]);
    } else if (measDate) {
        // Without their own time origin the onsets count from the first sample
        shift = -firstTime;
    }
    mne::Annotations moved;
    for (mne::Annotation annotation : stored) {
        annotation.onset -= shift;
        moved.push_back(std::move(annotation));
    }
    return moved.crop(firstTime, firstTime + end);
}

} // namespace

//=============================================================================================================

mne::Expected<mne::detail::FIFFRawDirectory> mne::detail::read_raw_directory(FIFFStream& stream, Info& info, bool allowMaxShield)
{
    const std::string name = stream.stream_name();
    if (!stream.open()) {
        return fail(ErrorCode::Io, "cannot open {}", name);
    }
    if (stream.dirtree()->dir_tree_find(FIFFB_MEAS).empty()) {
        return fail(ErrorCode::NotFound, "no measurement in {}", name);
    }
    FIFFRawDirectory index;
    std::shared_ptr<FIFFDirNode> meas;
    if (!stream.read_meas_info(stream.dirtree(), info, meas)) {
        return fail(ErrorCode::Format, "cannot read the measurement info of {}", name);
    }

    // The block of interest, as mne.io.read_raw_fif looks for it
    std::vector<std::shared_ptr<FIFFDirNode>> blocks = meas->dir_tree_find(FIFFB_RAW_DATA);
    if (blocks.empty()) {
        blocks = meas->dir_tree_find(FIFFB_CONTINUOUS_DATA);
    }
    if (blocks.empty()) {
        blocks = meas->dir_tree_find(FIFFB_SMSH_RAW_DATA);
        if (blocks.empty()) {
            return fail(ErrorCode::NotFound, "no raw data in {}", name);
        }
        if (!allowMaxShield) {
            return fail(ErrorCode::Format, "{} holds raw Internal Active Shielding data, which must be processed with MaxFilter first", name);
        }
    }
    const std::vector<FIFFDirEntry>& dir = blocks.front()->dir;
    // An empty directory or no channels would leave no buffer to index and no sample count to derive
    if (dir.empty()) {
        return fail(ErrorCode::Format, "the raw data block of {} is empty", name);
    }
    if (info.nchan <= 0) {
        return fail(ErrorCode::Format, "the measurement info of {} reports {} channels", name, info.nchan);
    }
    const auto readInt = [&stream](const FIFFDirEntry& entry) -> std::optional<fiff_int_t> {
        const std::optional<FIFFTag> tag = stream.read_tag(entry.pos);
        const fiff_int_t* value = tag ? tag->to_int() : nullptr;
        return value ? std::optional<fiff_int_t>(*value) : std::nullopt;
    };

    std::size_t first = 0;
    fiff_int_t firstSamp = 0;
    fiff_int_t firstSkip = 0;
    if (dir[first].kind == FIFF_FIRST_SAMPLE) {
        const std::optional<fiff_int_t> value = readInt(dir[first++]);
        if (!value) {
            return fail(ErrorCode::Format, "cannot read the first sample of {}", name);
        }
        firstSamp = *value;
    }
    // An initial skip can only be applied once the buffer size is known
    if (first < dir.size() && dir[first].kind == FIFF_DATA_SKIP) {
        const std::optional<fiff_int_t> value = readInt(dir[first++]);
        if (!value) {
            return fail(ErrorCode::Format, "cannot read the initial skip of {}", name);
        }
        firstSkip = *value;
    }

    index.firstSample = firstSamp;
    fiff_int_t nskip = 0;
    for (std::size_t k = first; k < dir.size(); ++k) {
        const FIFFDirEntry& ent = dir[k];
        if (ent.kind == FIFF_DATA_SKIP) {
            const std::optional<fiff_int_t> value = readInt(ent);
            if (!value) {
                return fail(ErrorCode::Format, "cannot read a skip of {}", name);
            }
            nskip = *value;
            continue;
        }
        if (ent.kind != FIFF_DATA_BUFFER) {
            continue;
        }
        fiff_int_t bytesPerValue = 0;
        switch (ent.type) {
            case FIFFT_DAU_PACK16:
            case FIFFT_SHORT:
                bytesPerValue = 2;
                break;
            case FIFFT_FLOAT:
            case FIFFT_INT:
                bytesPerValue = 4;
                break;
            case FIFFT_DOUBLE:
                bytesPerValue = 8;
                break;
            default:
                return fail(ErrorCode::Format, "{} has data buffers of type {}, which cannot be read", name, ent.type);
        }
        const fiff_int_t nsamp = ent.size / (bytesPerValue * info.nchan);
        if (firstSkip > 0) {
            firstSamp += nsamp * firstSkip;
            index.firstSample = firstSamp;
            firstSkip = 0;
        }
        if (nskip > 0) {
            // A skip has the default entry (kind -1); readers fill it with zeros
            index.buffers.push_back({FIFFDirEntry{}, firstSamp, firstSamp + nskip * nsamp - 1, nskip * nsamp});
            firstSamp += nskip * nsamp;
            nskip = 0;
        }
        index.buffers.push_back({ent, firstSamp, firstSamp + nsamp - 1, nsamp});
        firstSamp += nsamp;
    }
    index.lastSample = firstSamp - 1;
    info.filename = name;
    return index;
}

//=============================================================================================================

namespace
{

mne::Expected<Raw> readRawFif(std::unique_ptr<FIFFStream> stream, bool allow_maxshield)
{
    Raw data;
    Info& info = data.info;
    auto index = mne::detail::read_raw_directory(*stream, info, allow_maxshield);
    if (!index) {
        return std::unexpected(index.error());
    }
    auto source = std::make_unique<FIFFRawSource>();
    source->rawdir = std::move(index->buffers);
    data.first_samp = index->firstSample;
    data.last_samp = index->lastSample;
    data.cals.resize(info.nchan);
    for (fiff_int_t k = 0; k < info.nchan; ++k) {
        data.cals[k] = static_cast<double>(info.chs[k].range) * info.chs[k].cal;
    }
    data.annotations = annotations_of_raw(*stream, data);
    source->file = std::move(stream);
    source->file->close();
    data.source = std::move(source);

    mne::Log::info("\tRange : {} ... {}  =  {:9.3f} ... {:9.3f} secs", data.first_samp, data.last_samp, static_cast<double>(data.first_samp) / data.info.sfreq, static_cast<double>(data.last_samp) / data.info.sfreq);
    return data;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool FIFFRawSource::read_segment(const Raw& raw,
                                 MatrixXd& data,
                                 MatrixXd& times,
                                 SparseMatrix<double>& multSegment,
                                 fiff_int_t from,
                                 fiff_int_t to,
                                 const RowVectorXi& sel,
                                 bool do_debug) const
{
    bool projAvailable = true;

    if (raw.proj.size() == 0) {
        projAvailable = false;
    }

    if (from == -1)
        from = raw.first_samp;
    if (to == -1)
        to = raw.last_samp;
    //
    //  Initial checks
    //
    if (from < raw.first_samp)
        from = raw.first_samp;
    if (to > raw.last_samp)
        to = raw.last_samp;
    //
    if (from > to) {
        mne::Log::warning("No data in this range");
        return false;
    }
    //
    //  Initialize the data and calibration vector
    //
    std::int32_t nchan = raw.info.nchan;
    std::int32_t dest = 0; //1;
    std::int32_t i, k, r;

    using T = Eigen::Triplet<double>;
    std::vector<T> tripletList;
    tripletList.reserve(nchan);
    for (i = 0; i < nchan; ++i)
        tripletList.push_back(T(i, i, raw.cals[i]));

    SparseMatrix<double> cal(nchan, nchan);
    cal.setFromTriplets(tripletList.begin(), tripletList.end());
    //    cal.makeCompressed();

    MatrixXd mult_full;
    //
    if (sel.size() == 0) {
        data = MatrixXd(nchan, to - from + 1);
        //            data->setZero();
        if (projAvailable || raw.comp.kind != -1) {
            if (!projAvailable)
                mult_full = raw.comp.data.data * cal;
            else if (raw.comp.kind == -1)
                mult_full = raw.proj * cal;
            else
                mult_full = raw.proj * raw.comp.data.data * cal;
        }
    } else {
        data = MatrixXd(sel.size(), to - from + 1);
        //            data->setZero();

        MatrixXd selVect(sel.size(), nchan);

        selVect.setZero();

        if (!projAvailable && raw.comp.kind == -1) {
            tripletList.clear();
            tripletList.reserve(sel.size());
            for (i = 0; i < sel.size(); ++i)
                tripletList.push_back(T(i, i, raw.cals[sel[i]]));
            cal = SparseMatrix<double>(sel.size(), sel.size());
            cal.setFromTriplets(tripletList.begin(), tripletList.end());
        } else {
            if (!projAvailable) {
                for (i = 0; i < sel.size(); ++i)
                    selVect.row(i) = raw.comp.data.data.block(sel[i], 0, 1, nchan);
                mult_full = selVect * cal;
            } else if (raw.comp.kind == -1) {
                for (i = 0; i < sel.size(); ++i)
                    selVect.row(i) = raw.proj.block(sel[i], 0, 1, nchan);

                mult_full = selVect * cal;
            } else {
                for (i = 0; i < sel.size(); ++i)
                    selVect.row(i) = raw.proj.block(sel[i], 0, 1, nchan);

                mult_full = selVect * raw.comp.data.data * cal;
            }
        }
    }

    //
    // Make mult sparse
    //
    tripletList.clear();
    tripletList.reserve(mult_full.rows() * mult_full.cols());
    for (i = 0; i < mult_full.rows(); ++i)
        for (k = 0; k < mult_full.cols(); ++k)
            if (mult_full(i, k) != 0)
                tripletList.push_back(T(i, k, mult_full(i, k)));

    SparseMatrix<double> mult(mult_full.rows(), mult_full.cols());
    if (tripletList.size() > 0)
        mult.setFromTriplets(tripletList.begin(), tripletList.end());
    //    mult.makeCompressed();

    //

    FIFFStream& fid = *this->file;
    const bool open_here = !fid.is_open();
    if (open_here && !fid.reopen()) {
        mne::Log::warning("Cannot open file {}", raw.info.filename);
        return false;
    }

    MatrixXd one;
    fiff_int_t first_pick, last_pick, picksamp;
    for (const FIFFRawDir& thisRawDir : this->rawdir) {
        //
        //  Do we need this buffer
        //
        if (thisRawDir.last >= from) {
            if (thisRawDir.ent.kind == -1) {
                //
                //  Take the easy route: skip is translated to zeros
                //
                if (do_debug)
                    mne::Log::debug("S");
                if (sel.cols() <= 0)
                    one.resize(nchan, thisRawDir.nsamp);
                else
                    one.resize(sel.cols(), thisRawDir.nsamp);

                one.setZero();
            } else {
                std::optional<FIFFTag> t_pTag;
                t_pTag = fid.read_tag(thisRawDir.ent.pos);
                //
                //   Depending on the state of the projection and selection
                //   we proceed a little bit differently
                //
                if (mult.cols() == 0) {
                    if (sel.cols() == 0) {
                        if (t_pTag->type == FIFFT_DAU_PACK16)
                            one = cal * (Map<const MatrixDau16>(t_pTag->to_dau_pack16(), nchan, thisRawDir.nsamp)).cast<double>();
                        else if (t_pTag->type == FIFFT_INT)
                            one = cal * (Map<const MatrixXi>(t_pTag->to_int(), nchan, thisRawDir.nsamp)).cast<double>();
                        else if (t_pTag->type == FIFFT_FLOAT)
                            one = cal * (Map<const MatrixXf>(t_pTag->to_float(), nchan, thisRawDir.nsamp)).cast<double>();
                        else if (t_pTag->type == FIFFT_SHORT)
                            one = cal * (Map<const MatrixShort>(t_pTag->to_short(), nchan, thisRawDir.nsamp)).cast<double>();
                        else if (t_pTag->type == FIFFT_DOUBLE)
                            one = cal * Map<const MatrixXd>(t_pTag->to_double(), nchan, thisRawDir.nsamp);
                        else {
                            mne::Log::warning("Data Storage Format not known yet [1]!! Type: {}\n", t_pTag->type);
                            if (open_here)
                                this->file->close();
                            return false;
                        }
                    } else {
                        //ToDo find a faster solution for this!! --> make cal and mul sparse like in MATLAB
                        MatrixXd newData(sel.cols(), thisRawDir.nsamp); //ToDo this can be done much faster, without newData

                        if (t_pTag->type == FIFFT_DAU_PACK16) {
                            MatrixXd tmp_data = (Map<const MatrixDau16>(t_pTag->to_dau_pack16(), nchan, thisRawDir.nsamp)).cast<double>();

                            for (r = 0; r < sel.size(); ++r)
                                newData.block(r, 0, 1, thisRawDir.nsamp) = tmp_data.block(sel[r], 0, 1, thisRawDir.nsamp);
                        } else if (t_pTag->type == FIFFT_INT) {
                            MatrixXd tmp_data = (Map<const MatrixXi>(t_pTag->to_int(), nchan, thisRawDir.nsamp)).cast<double>();

                            for (r = 0; r < sel.size(); ++r)
                                newData.block(r, 0, 1, thisRawDir.nsamp) = tmp_data.block(sel[r], 0, 1, thisRawDir.nsamp);
                        } else if (t_pTag->type == FIFFT_FLOAT) {
                            MatrixXd tmp_data = (Map<const MatrixXf>(t_pTag->to_float(), nchan, thisRawDir.nsamp)).cast<double>();

                            for (r = 0; r < sel.size(); ++r)
                                newData.block(r, 0, 1, thisRawDir.nsamp) = tmp_data.block(sel[r], 0, 1, thisRawDir.nsamp);
                        } else if (t_pTag->type == FIFFT_SHORT) {
                            MatrixXd tmp_data = (Map<const MatrixShort>(t_pTag->to_short(), nchan, thisRawDir.nsamp)).cast<double>();

                            for (r = 0; r < sel.size(); ++r)
                                newData.block(r, 0, 1, thisRawDir.nsamp) = tmp_data.block(sel[r], 0, 1, thisRawDir.nsamp);
                        } else if (t_pTag->type == FIFFT_DOUBLE) {
                            MatrixXd tmp_data = Map<const MatrixXd>(t_pTag->to_double(), nchan, thisRawDir.nsamp);

                            for (r = 0; r < sel.size(); ++r)
                                newData.block(r, 0, 1, thisRawDir.nsamp) = tmp_data.block(sel[r], 0, 1, thisRawDir.nsamp);
                        } else {
                            mne::Log::warning("Data Storage Format not known yet [2]!! Type: {}\n", t_pTag->type);
                            if (open_here)
                                this->file->close();
                            return false;
                        }

                        one = cal * newData;
                    }
                } else {
                    if (t_pTag->type == FIFFT_DAU_PACK16)
                        one = mult * (Map<const MatrixDau16>(t_pTag->to_dau_pack16(), nchan, thisRawDir.nsamp)).cast<double>();
                    else if (t_pTag->type == FIFFT_INT)
                        one = mult * (Map<const MatrixXi>(t_pTag->to_int(), nchan, thisRawDir.nsamp)).cast<double>();
                    else if (t_pTag->type == FIFFT_FLOAT)
                        one = mult * (Map<const MatrixXf>(t_pTag->to_float(), nchan, thisRawDir.nsamp)).cast<double>();
                    else if (t_pTag->type == FIFFT_SHORT)
                        one = mult * (Map<const MatrixShort>(t_pTag->to_short(), nchan, thisRawDir.nsamp)).cast<double>();
                    else if (t_pTag->type == FIFFT_DOUBLE)
                        one = mult * Map<const MatrixXd>(t_pTag->to_double(), nchan, thisRawDir.nsamp);
                    else {
                        mne::Log::warning("Data Storage Format not known yet [3]!! Type: {}\n", t_pTag->type);
                        if (open_here)
                            this->file->close();
                        return false;
                    }
                }
            }
            //
            //  The picking logic is a bit complicated
            //
            if (to >= thisRawDir.last && from <= thisRawDir.first) {
                //
                //  We need the whole buffer
                //
                first_pick = 0; //1;
                last_pick = thisRawDir.nsamp - 1;
                if (do_debug)
                    mne::Log::debug("W");
            } else if (from > thisRawDir.first) {
                first_pick = from - thisRawDir.first; // + 1;
                if (to < thisRawDir.last) {
                    //
                    //  Something from the middle
                    //
                    last_pick = thisRawDir.nsamp + to - thisRawDir.last - 1; //is this alright?
                    if (do_debug)
                        mne::Log::debug("M");
                } else {
                    //
                    //  From the middle to the end
                    //
                    last_pick = thisRawDir.nsamp - 1;
                    if (do_debug)
                        mne::Log::debug("E");
                }
            } else {
                //
                //  From the beginning to the middle
                //
                first_pick = 0;                    //1;
                last_pick = to - thisRawDir.first; // + 1;
                if (do_debug)
                    mne::Log::debug("B");
            }
            //
            //  Now we are ready to pick
            //
            picksamp = last_pick - first_pick + 1;

            if (do_debug) {
                mne::Log::debug("first_pick: {}", first_pick);
                mne::Log::debug("last_pick: {}", last_pick);
                mne::Log::debug("picksamp: {}", picksamp);
            }

            if (picksamp > 0) {
                //                    for(r = 0; r < data->rows(); ++r)
                //                        for(c = 0; c < picksamp; ++c)
                //                            (*data)(r,dest + c) = one(r,first_pick + c);
                data.block(0, dest, data.rows(), picksamp) = one.block(0, first_pick, data.rows(), picksamp);

                dest += picksamp;
            }
        }
        //
        //  Done?
        //
        if (thisRawDir.last >= to) {
            break;
        }
    }

    if (mult.cols() == 0)
        multSegment = cal;
    else
        multSegment = mult;

    if (open_here) {
        this->file->close();
    }

    times = MatrixXd(1, to - from + 1);

    for (i = 0; i < times.cols(); ++i)
        times(0, i) = static_cast<float>(from + i) / raw.info.sfreq;

    return true;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Raw> mne::read_raw_fif(const std::filesystem::path& path, bool allow_maxshield)
{
    auto bytes = mne::FileByteStream::open(path, mne::FileByteStream::Mode::Read);
    if (!bytes) {
        return mne::fail(mne::ErrorCode::Io, "cannot open {}", mne::utf8_from_path(path));
    }
    return readRawFif(std::make_unique<FIFFStream>(std::move(bytes), mne::utf8_from_path(path)), allow_maxshield);
}

//=============================================================================================================

mne::Expected<Raw> mne::read_raw_fif(std::unique_ptr<mne::ByteStream> bytes, bool allow_maxshield)
{
    if (!bytes) {
        return mne::fail(mne::ErrorCode::Io, "no raw data bytes");
    }
    return readRawFif(std::make_unique<FIFFStream>(std::move(bytes)), allow_maxshield);
}

//=============================================================================================================

FIFFRawSource* mne::fiff_raw_source(Raw& raw)
{
    return dynamic_cast<FIFFRawSource*>(raw.source.get());
}

//=============================================================================================================

const FIFFRawSource* mne::fiff_raw_source(const Raw& raw)
{
    return dynamic_cast<const FIFFRawSource*>(raw.source.get());
}

//=============================================================================================================

bool mne::write_raw_fif(const std::filesystem::path& path,
                        const Raw& raw,
                        const RowVectorXi& picks,
                        int decim,
                        int from,
                        int to)
{
    if (decim < 1)
        decim = 1;

    int firstSamp = (from >= 0) ? from : raw.first_samp;
    int lastSamp = (to >= 0) ? to : raw.last_samp;

    if (firstSamp > lastSamp) {
        mne::Log::warning("[write_raw_fif] Invalid sample range.");
        return false;
    }

    // start_writing_raw picks the channels itself; picking info here as well applied picks twice.
    Info outInfo = raw.info;

    // Adjust sampling frequency for decimation
    if (decim > 1) {
        outInfo.sfreq = raw.info.sfreq / static_cast<float>(decim);
    }

    // Use the standard start_writing_raw pipeline
    RowVectorXd calsOut;
    auto pStream = FIFFStream::start_writing_raw(path, outInfo, calsOut, picks);
    if (!pStream) {
        mne::Log::warning("[write_raw_fif] Cannot start writing raw file.");
        return false;
    }

    // Without this the copy restarts at sample 0 instead of at its position in the recording.
    int firstOut = firstSamp / decim;
    pStream->write_int(FIFF_FIRST_SAMPLE, &firstOut);

    // Write data in blocks
    const int blockSize = 2000;
    int blockSamples = decim * blockSize;

    for (int samp = firstSamp; samp <= lastSamp; samp += blockSamples) {
        int nsamp = std::min(blockSamples, lastSamp - samp + 1);

        MatrixXd segData;
        MatrixXd segTimes;
        if (!raw.read_raw_segment(segData, segTimes, samp, samp + nsamp - 1, picks)) {
            mne::Log::warning("[write_raw_fif] Error reading data at sample {}", samp);
            pStream->finish_writing_raw(&raw.annotations, raw.info.meas_date);
            return false;
        }

        // Decimate if needed
        if (decim > 1) {
            int nOut = (nsamp + decim - 1) / decim;
            MatrixXd decimData(segData.rows(), nOut);
            for (int s = 0, idx = 0; s < nsamp && idx < nOut; s += decim, ++idx) {
                decimData.col(idx) = segData.col(s);
            }
            segData = decimData;
        }

        pStream->write_raw_buffer(segData, calsOut);
    }

    // As raw.save: every annotation of the recording, mne.io.read_raw_fif crops them to the data written
    pStream->finish_writing_raw(&raw.annotations, raw.info.meas_date);

    mne::Log::info("[write_raw_fif] Saved raw data from sample {} to {} (decim= {} )", firstSamp, lastSamp, decim);
    return true;
}

//=============================================================================================================

Expected<void> mne::save_raw(const std::filesystem::path& path, const Info& info, int first_samp, const MatrixXd& data, const Annotations& annotations)
{
    if (data.rows() != info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("save_raw: {} rows of data for {} channels", data.rows(), info.nchan)));
    }
    RowVectorXd cals;
    std::unique_ptr<FIFFStream> stream = FIFFStream::start_writing_raw(path, info, cals);
    if (!stream) {
        return std::unexpected(Error(ErrorCode::Io, std::format("save_raw: cannot write {}", utf8_from_path(path))));
    }
    stream->write_int(FIFF_FIRST_SAMPLE, &first_samp);
    const RowVectorXd inverse = cals.cwiseInverse();
    constexpr Index block = 2000;
    for (Index from = 0; from < data.cols(); from += block) {
        const Index count = std::min(block, data.cols() - from);
        const MatrixXf buffer = (inverse.transpose().asDiagonal() * data.middleCols(from, count)).cast<float>();
        stream->write_float(FIFF_DATA_BUFFER, buffer.data(), static_cast<fiff_int_t>(buffer.size()));
    }
    stream->finish_writing_raw(&annotations, info.meas_date);
    return {};
}
