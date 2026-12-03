//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     filtered_raw_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Johannes Behrens <behrens@neoscan-solutions.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Implementation of @ref mne::detail::FilteredRawReader.
 *
 * Implements buffer-list construction by walking the @c FIFFB_RAW_DATA
 * block tree, per-buffer file seek/read with on-the-fly type conversion
 * to single precision and SSP/CTF application as the buffers stream
 * through.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "filtered_raw_reader.h"

#include <mne/channels/channel_selection.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_name.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>
#include <sstream>
#include <algorithm>
#include <complex>
#include <iterator>
#include <string>
#include <string_view>
#include <cmath>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;
using namespace mne::detail;

constexpr int FAIL = -1;
constexpr int OK = 0;

#if defined(_WIN32) || defined(_WIN64)
#define snprintf _snprintf
#define vsnprintf _vsnprintf
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#endif

namespace mne::detail
{

/** Row-major float matrix (file-local convenience alias). */
using RowMajorMatrixXf = FilteredRawReader::RowMajorMatrixXf;

/**
 * @brief Circular ring buffer for managing raw-data matrix allocations.
 *
 * Each slot tracks a single RowMajorMatrixXf.  When a slot is reused the
 * previous occupant is evicted by resizing it to 0x0, which releases its
 * heap storage while keeping the Eigen object itself alive.
 */
struct RawRingBuffer
{
    struct Entry
    {
        RowMajorMatrixXf* user = nullptr;
    };

    std::vector<Entry> entries;
    int next = 0;

    explicit RawRingBuffer(int nslots)
    : entries(static_cast<size_t>(nslots))
    , next(0)
    {
    }

    /** Allocate (or reclaim) an entry for @p res with dimensions @p nrow x @p ncol. */
    void allocate(int nrow, int ncol, RowMajorMatrixXf* res)
    {
        if (next >= static_cast<int>(entries.size()))
            next = 0;
        Entry& e = entries[static_cast<size_t>(next++)];
        if (e.user) // evict old occupant
            e.user->resize(0, 0);
        res->resize(nrow, ncol);
        e.user = res;
    }
};

}

//============================= misc_util.c =============================

//============================= mne_apply_filter.c =============================

namespace mne::detail
{

/**
 * @brief Pre-computed frequency-domain filter state used for FFT-based raw data filtering.
 *
 * Holds the frequency response arrays (normal + EOG) and an FFT
 * pre-calculation buffer.  Owned by FilteredRawReader via unique_ptr.
 */
struct RawFilterResponse
{
    std::vector<float> freq_resp;     /**< Frequency response. */
    std::vector<float> eog_freq_resp; /**< Frequency response (EOG). */
    std::vector<float> precalc;       /**< Pre-calculated data for FFT. */

    explicit RawFilterResponse(int resp_size)
    : freq_resp(static_cast<size_t>(resp_size), 1.0f)
    , eog_freq_resp(static_cast<size_t>(resp_size), 1.0f)
    {
    }
};

}

static int mne_compare_filters(const DipoleFitFilterSettings& f1,
                               const DipoleFitFilterSettings& f2)
/*
      * Return 0 if the two filter definitions are same, 1 otherwise
      */
{
    if (f1.filter_on != f2.filter_on ||
        std::fabs(f1.lowpass - f2.lowpass) > 0.1 ||
        std::fabs(f1.lowpass_width - f2.lowpass_width) > 0.1 ||
        std::fabs(f1.highpass - f2.highpass) > 0.1 ||
        std::fabs(f1.highpass_width - f2.highpass_width) > 0.1 ||
        std::fabs(f1.eog_lowpass - f2.eog_lowpass) > 0.1 ||
        std::fabs(f1.eog_lowpass_width - f2.eog_lowpass_width) > 0.1 ||
        std::fabs(f1.eog_highpass - f2.eog_highpass) > 0.1 ||
        std::fabs(f1.eog_highpass_width - f2.eog_highpass_width) > 0.1)
        return 1;
    else
        return 0;
}

//============================= mne_fft.c =============================

void mne_fft_ana(float* data, int np, std::vector<float>& /*precalc*/)
/*
      * FFT analysis for real data, in place, FFTPACK rfftf layout:
      * r0, r1, i1, r2, i2, ..., and r(np/2) last when np is even.
      */
{
    Eigen::FFT<float> fft;
    std::vector<float> in(data, data + np);
    std::vector<std::complex<float>> spec;
    fft.fwd(spec, in);
    data[0] = spec[0].real();
    for (int k = 1, p = 1; p < np; ++k) {
        data[p++] = spec[k].real();
        if (p < np)
            data[p++] = spec[k].imag();
    }
}

void mne_fft_syn(float* data, int np, std::vector<float>& /*precalc*/)
/*
      * Inverse of mne_fft_ana (FFTPACK rfftb followed by MNE-C's 1/np scaling)
      */
{
    Eigen::FFT<float> fft;
    std::vector<std::complex<float>> spec(np);
    spec[0] = std::complex<float>(data[0], 0.0f);
    for (int k = 1, p = 1; p < np; ++k) {
        const float re = data[p++];
        const float im = p < np ? data[p++] : 0.0f;
        spec[k] = std::complex<float>(re, im);
        spec[np - k] = std::conj(spec[k]);
    }
    std::vector<float> out;
    fft.inv(out, spec);
    std::copy(out.begin(), out.begin() + np, data);
}

int mne_apply_filter(const DipoleFitFilterSettings& filter, RawFilterResponse* d, float* data, int ns, int zero_pad, float dc_offset, int kind)
/*
 * Do the magick trick
 */
{
    int k, p, n;
    float* freq_resp;

    if (ns != filter.size + 2 * filter.taper_size) {
        mne::Log::critical("Incorrect data length in apply_filter");
        return FAIL;
    }
    /*
   * Zero padding
   */
    if (zero_pad) {
        for (k = 0; k < filter.taper_size; k++)
            data[k] = 0.0;
        for (k = filter.taper_size + filter.size; k < ns; k++)
            data[k] = 0.0;
    }
    if (!filter.filter_on) /* Nothing else to do */
        return OK;
    /*
   * Make things nice by compensating for the dc offset
   */
    if (dc_offset != 0.0) {
        for (k = filter.taper_size; k < filter.taper_size + filter.size; k++)
            data[k] = data[k] - dc_offset;
    }
    if (!d)
        return OK;
    if (d->freq_resp.empty())
        return OK;
    /*
   * Next comes the FFT
   */
    mne_fft_ana(data, ns, d->precalc);
    /*
   * Multiply with the frequency response
   * See FFTpack doc for details of the arrangement
   */
    n = ns % 2 == 0 ? ns / 2 : (ns + 1) / 2;
    p = 0;
    /*
   * No imaginary part for the DC component
   */
    if (kind == FIFFV_EOG_CH)
        freq_resp = d->eog_freq_resp.data();
    else
        freq_resp = d->freq_resp.data();
    data[p] = data[p] * freq_resp[0];
    p++;
    /*
   * The other components
   */
    for (k = 1; k < n; k++) {
        data[p] = data[p] * freq_resp[k];
        p++;
        data[p] = data[p] * freq_resp[k];
        p++;
    }
    /*
   * Then the last value
   */
    if (ns % 2 == 0)
        data[p] = data[p] * freq_resp[k];

    mne_fft_syn(data, ns, d->precalc);

    return OK;
}

std::unique_ptr<RawFilterResponse> mne_create_filter_response(const DipoleFitFilterSettings& filter,
                                                              float sfreq,
                                                              int* highpass_effective)
/*
      * Create a frequency response
      */
{
    int resp_size;
    int k, s, w, f;
    int highpasss, lowpasss;
    int highpass_widths, lowpass_widths;
    float lowpass, highpass, lowpass_width, highpass_width;
    float* freq_resp;
    float pi4 = static_cast<float>(std::numbers::pi / 4.0);
    float mult, add, c;

    resp_size = (filter.size + 2 * filter.taper_size) / 2 + 1;

    auto filter_data = std::make_unique<RawFilterResponse>(resp_size);
    *highpass_effective = false;

    for (f = 0; f < 2; f++) {
        highpass = f == 0 ? filter.highpass : filter.eog_highpass;
        highpass_width = f == 0 ? filter.highpass_width : filter.eog_highpass_width;
        lowpass = f == 0 ? filter.lowpass : filter.eog_lowpass;
        lowpass_width = f == 0 ? filter.lowpass_width : filter.eog_lowpass_width;
        freq_resp = f == 0 ? filter_data->freq_resp.data() : filter_data->eog_freq_resp.data();
        /*
     * Start simple first
     */
        highpasss = ((resp_size - 1) * highpass) / (0.5 * sfreq);
        lowpasss = ((resp_size - 1) * lowpass) / (0.5 * sfreq);

        lowpass_widths = ((resp_size - 1) * lowpass_width) / (0.5 * sfreq);
        lowpass_widths = (lowpass_widths + 1) / 2; /* What user specified */

        if (filter.highpass_width > 0.0) {
            highpass_widths = ((resp_size - 1) * highpass_width) / (0.5 * sfreq);
            highpass_widths = (highpass_widths + 1) / 2; /* What user specified */
        } else
            highpass_widths = 3; /* Minimal */

        if (filter.filter_on) {
            mne::Log::info("filter : {:7.3f} ... {:6.1f} Hz   bins : {} ... {} of {} hpw : {} lpw : {}\n", highpass, lowpass, highpasss, lowpasss, resp_size, highpass_widths, lowpass_widths);
        }
        if (highpasss > highpass_widths + 1) {
            w = highpass_widths;
            mult = 1.0 / w;
            add = 3.0;
            for (k = 0; k < highpasss - w + 1; k++)
                freq_resp[k] = 0.0;
            for (k = -w + 1, s = highpasss - w + 1; k < w; k++, s++) {
                if (s >= 0 && s < resp_size) {
                    c = cos(pi4 * (k * mult + add));
                    freq_resp[s] = freq_resp[s] * c * c;
                }
            }
            *highpass_effective = true;
        } else
            *highpass_effective = *highpass_effective || (filter.highpass == 0.0);

        if (lowpass_widths > 0) {
            w = lowpass_widths;
            mult = 1.0 / w;
            add = 1.0;
            for (k = -w + 1, s = lowpasss - w + 1; k < w; k++, s++) {
                if (s >= 0 && s < resp_size) {
                    c = cos(pi4 * (k * mult + add));
                    freq_resp[s] = freq_resp[s] * c * c;
                }
            }
            for (k = s; k < resp_size; k++)
                freq_resp[k] = 0.0;
        } else {
            for (k = lowpasss; k < resp_size; k++)
                freq_resp[k] = 0.0;
        }
        if (filter.filter_on) {
            if (*highpass_effective)
                mne::Log::info("Highpass filter will work as specified.\n");
            else
                mne::Log::warning("NOTE: Highpass filter omitted due to a too low corner frequency.\n");
        } else
            mne::Log::warning("NOTE: Filter is presently switched off.\n");
    }
    return filter_data;
}

//============================= mne_raw_routines.c =============================

int mne_read_raw_buffer_t( //fiffFile     in,        /* Input file */
    FIFFStream& stream,
    const FIFFDirEntry& ent,                  /* The directory entry to read */
    RowMajorMatrixXf& data,                   /* Matrix [npick x nsamp] to fill */
    int nchan,                                /* Number of channels in the data */
    int nsamp,                                /* Expected number of samples */
    const std::vector<mne::ChannelInfo>& chs, /* Channel info for ALL channels */
    int* pickno,                              /* Which channels to pick */
    int npick)                                /* How many */

{
    std::optional<FIFFTag> t_pTag;
    //    fiffTagRec   tag;
    const fiff_short_t* this_samples;
    const fiff_float_t* this_samplef;
    const fiff_int_t* this_sample;

    int s, c;

    //    tag.data = NULL;

    Eigen::VectorXi pickno_vec;
    if (npick == 0) {
        pickno_vec = Eigen::VectorXi::LinSpaced(nchan, 0, nchan - 1);
        pickno = pickno_vec.data();
        npick = nchan;
    }

    Eigen::VectorXf mult(npick);
    for (c = 0; c < npick; c++)
        mult[c] = chs[pickno[c]].cal * chs[pickno[c]].range;

    //    if (fiff_read_this_tag(in->fd,ent->pos,&tag) ==  FIFF_FAIL)
    //        goto bad;
    if (t_pTag = stream.read_tag(ent.pos); !t_pTag)
        return FAIL;

    if (ent.type == FIFFT_FLOAT) {
        if (static_cast<int>(t_pTag->size() / (sizeof(fiff_float_t) * nchan)) != nsamp) {
            mne::Log::critical("Incorrect number of samples in buffer.");
            return FAIL;
        }
        this_samplef = t_pTag->to_float();
        for (s = 0; s < nsamp; s++, this_samplef += nchan) {
            for (c = 0; c < npick; c++)
                data(c, s) = mult[c] * this_samplef[pickno[c]];
        }
    } else if (ent.type == FIFFT_SHORT || ent.type == FIFFT_DAU_PACK16) {
        if (static_cast<int>(t_pTag->size() / (sizeof(fiff_short_t) * nchan)) != nsamp) {
            mne::Log::critical("Incorrect number of samples in buffer.");
            return FAIL;
        }
        this_samples = reinterpret_cast<fiff_short_t*>(t_pTag->data());
        for (s = 0; s < nsamp; s++, this_samples += nchan) {
            for (c = 0; c < npick; c++)
                data(c, s) = mult[c] * this_samples[pickno[c]];
        }
    } else if (ent.type == FIFFT_INT) {
        if (static_cast<int>(t_pTag->size() / (sizeof(fiff_int_t) * nchan)) != nsamp) {
            mne::Log::critical("Incorrect number of samples in buffer.");
            return FAIL;
        }
        this_sample = t_pTag->to_int();
        for (s = 0; s < nsamp; s++, this_sample += nchan) {
            for (c = 0; c < npick; c++)
                data(c, s) = mult[c] * this_sample[pickno[c]];
        }
    } else if (ent.type == FIFFT_DOUBLE) {
        if (static_cast<int>(t_pTag->size() / (sizeof(double) * nchan)) != nsamp) {
            mne::Log::critical("Incorrect number of samples in buffer.");
            return FAIL;
        }
        const double* this_sampled = t_pTag->to_double();
        for (s = 0; s < nsamp; s++, this_sampled += nchan) {
            for (c = 0; c < npick; c++)
                data(c, s) = static_cast<float>(mult[c] * this_sampled[pickno[c]]);
        }
    } else {
        mne::Log::critical("We are not prepared to handle raw data type: {}", ent.type);
        return FAIL;
    }
    return OK;
}

namespace
{

/** The digital trigger channel whose range is forced to 1. */
constexpr std::string_view DEFAULT_TRIGGER_CH = "STI 014";

// The raw data block of a file (MNE-C find_raw).
std::shared_ptr<FIFFDirNode> find_raw(const std::shared_ptr<FIFFDirNode>& node)
{
    std::vector<std::shared_ptr<FIFFDirNode>> temp = node->dir_tree_find(FIFFB_RAW_DATA);
    if (temp.empty())
        temp = node->dir_tree_find(FIFFB_CONTINUOUS_DATA);
    return temp.empty() ? nullptr : temp[0];
}

// The unprocessed MaxShield data block of a file (MNE-C find_maxshield).
std::shared_ptr<FIFFDirNode> find_maxshield(const std::shared_ptr<FIFFDirNode>& node)
{
    const std::vector<std::shared_ptr<FIFFDirNode>> temp = node->dir_tree_find(FIFFB_SMSH_RAW_DATA);
    return temp.empty() ? nullptr : temp[0];
}

// Samples per buffer, from the first data buffer of the raw directory; 0 if there is none.
int buffer_size(const std::vector<FIFFDirEntry>& dir, int nchan)
{
    for (const FIFFDirEntry& ent : dir) {
        if (ent.kind != FIFF_DATA_BUFFER)
            continue;
        if (ent.type == FIFFT_DAU_PACK16 || ent.type == FIFFT_SHORT)
            return static_cast<int>(ent.size / (nchan * sizeof(fiff_short_t)));
        if (ent.type == FIFFT_FLOAT)
            return static_cast<int>(ent.size / (nchan * sizeof(fiff_float_t)));
        if (ent.type == FIFFT_INT)
            return static_cast<int>(ent.size / (nchan * sizeof(fiff_int_t)));
        if (ent.type == FIFFT_DOUBLE)
            return static_cast<int>(ent.size / (nchan * sizeof(double)));
        mne::Log::critical("We are not prepared to handle raw data type: {}", ent.type);
        return 0;
    }
    mne::Log::critical("No raw data buffers available.");
    return 0;
}

} // namespace

constexpr auto APPROX_RING_BUF_SIZE = (600 * 1024 * 1024);

static int approx_ring_buf_size = APPROX_RING_BUF_SIZE;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FilteredRawReader::FilteredRawReader()
: first_samp(0)
, omit_samp(0)
, first_samp_old(0)
, omit_samp_old(0)
, nsamp(0)
, sss(nullptr)
, dig_trigger_mask(0)
{
}

//=============================================================================================================

FilteredRawReader::~FilteredRawReader()
{
    //    fiff_close(this->file);
    if (this->stream)
        this->stream->close();
    this->filename.clear();
    this->ch_names.clear();

    this->badlist.clear();

    this->dig_trigger.clear();
}

//=============================================================================================================

void FilteredRawReader::add_filter_response(int* highpass_effective)
/*
          * Add the standard filter frequency response function
          */
{
    /*
       * Free the previous filter definition
       */
    filter_data.reset();
    /*
       * Nothing more to do if there is no filter
       */
    if (!filter)
        return;
    /*
       * Create a new one
       */
    filter_data = mne_create_filter_response(*filter,
                                             info.sfreq,
                                             highpass_effective);
}

//=============================================================================================================

void FilteredRawReader::setup_filter_bufs()
/*
     * These will hold the filtered data
     */
{
    int nfilt_buf;
    int k;
    int firstsamp;
    int nring_buf;
    int highpass_effective;

    this->filt_bufs.clear();
    this->filt_ring.reset();

    if (!this->filter || filter->size <= 0)
        return;

    for (nfilt_buf = 0, firstsamp = this->first_samp - filter->taper_size;
         firstsamp < this->nsamp + this->first_samp;
         firstsamp = firstsamp + filter->size)
        nfilt_buf++;
#ifdef DEBUG
    mne::Log::info("{} filter buffers needed\n", nfilt_buf);
#endif
    this->filt_bufs.resize(nfilt_buf);
    for (k = 0, firstsamp = this->first_samp - filter->taper_size; k < nfilt_buf; k++,
        firstsamp = firstsamp + filter->size) {
        filt_bufs[k].ns = filter->size + 2 * filter->taper_size;
        filt_bufs[k].firsts = firstsamp;
        filt_bufs[k].lasts = firstsamp + filt_bufs[k].ns - 1;
        //        bufs[k].ent         = NULL;
        filt_bufs[k].nchan = info.nchan;
        filt_bufs[k].is_skip = false;
        filt_bufs[k].valid = false;
        filt_bufs[k].ch_filtered = Eigen::VectorXi::Zero(info.nchan);
    }
    nring_buf = static_cast<int>(approx_ring_buf_size / ((2 * filter->taper_size + filter->size) * static_cast<std::size_t>(info.nchan) * sizeof(float)));
    this->filt_ring = std::make_unique<RawRingBuffer>(nring_buf);
    add_filter_response(&highpass_effective);

    return;
}

//=============================================================================================================

bool FilteredRawReader::setFilter(const DipoleFitFilterSettings& newFilter)
{
    const bool sameLayout = filter && newFilter.size == filter->size && newFilter.taper_size == filter->taper_size;
    if (sameLayout && !mne_compare_filters(newFilter, *filter))
        return false;
    filter = std::make_unique<DipoleFitFilterSettings>(newFilter);
    if (sameLayout) {
        for (Buffer& buf : filt_bufs)
            buf.valid = false;
        int highpass_effective;
        add_filter_response(&highpass_effective);
    } else {
        setup_filter_bufs();
    }
    return true;
}

//=============================================================================================================

int FilteredRawReader::load_one_buffer(Buffer* buf)
/*
     * load just one
     */
{
    if (buf->ent.kind == FIFF_DATA_SKIP) {
        mne::Log::critical("Cannot load a skip");
        return FAIL;
    }
    if (buf->vals.size() == 0) { /* The data space may have been reused */
        buf->valid = false;
        ring->allocate(buf->nchan, buf->ns, &buf->vals);
    }
    if (buf->valid)
        return OK;

#ifdef DEBUG
    mne::Log::debug("Read buffer {} .. {}\n", buf->firsts, buf->lasts);
#endif

    if (mne_read_raw_buffer_t(*stream,
                              buf->ent,
                              buf->vals,
                              buf->nchan,
                              buf->ns,
                              info.chs,
                              nullptr, 0) != OK) {
        buf->valid = false;
        return FAIL;
    }
    buf->valid = true;
    return OK;
}

//=============================================================================================================

Eigen::VectorXi FilteredRawReader::match_channels(const ChannelSelection& sel, std::span<const ChannelInfo> chs)
{
    const auto nchan = static_cast<Eigen::Index>(sel.channels.size());
    Eigen::VectorXi picks = Eigen::VectorXi::Constant(nchan, -1);
    const auto matches = [&sel](Eigen::Index c, std::string_view ch_name) {
        std::string nospace = sel.channels[static_cast<std::size_t>(c)];
        std::erase(nospace, ' ');
        return mne::iequals(sel.channels[static_cast<std::size_t>(c)], ch_name) || mne::iequals(nospace, ch_name);
    };
    for (Eigen::Index c = 0; c < nchan; ++c) {
        for (std::size_t rc = 0; rc < chs.size(); ++rc) {
            if (matches(c, chs[rc].ch_name)) {
                picks[c] = static_cast<int>(rc);
                break;
            }
        }
    }
    // Try the channels again without the part after a dash
    for (Eigen::Index c = 0; c < nchan; ++c) {
        if (picks[c] != -1)
            continue;
        for (std::size_t rc = 0; rc < chs.size(); ++rc) {
            const std::string_view ch_name = chs[rc].ch_name;
            const auto dash = ch_name.find('-');
            if (dash != std::string_view::npos && matches(c, ch_name.substr(0, dash))) {
                picks[c] = static_cast<int>(rc);
                break;
            }
        }
    }
    return picks;
}

//=============================================================================================================

bool FilteredRawReader::projects_picked(const Eigen::VectorXi& picks) const
{
    for (const int pick : picks) {
        if (pick < 0)
            continue;
        for (Eigen::Index j = 0; j < proj.cols(); ++j)
            if (proj(pick, j) != (j == pick ? 1.0 : 0.0))
                return true;
    }
    return false;
}

//=============================================================================================================

int FilteredRawReader::pick_data(const Eigen::VectorXi* picks, int firsts, Eigen::Ref<RowMajorMatrixXf> picked)
/*
     * Data from a selection of channels
     */
{
    const int nrow = picks ? static_cast<int>(picks->size()) : info.nchan;
    if (picked.rows() != nrow) {
        mne::Log::warning("{}: the buffer has {} rows for {} channels", __func__, picked.rows(), nrow);
        return FAIL;
    }
    int ns = static_cast<int>(picked.cols());
    int k, s, p, start, c, fills;
    int ns2, s2;
    Buffer* this_buf;
    int need_some;

    if (firsts < first_samp) {
        for (s = 0, p = firsts; p < first_samp; s++, p++) {
            if (picks)
                for (c = 0; c < nrow; c++)
                    picked(c, s) = 0.0;
            else
                for (c = 0; c < info.nchan; c++)
                    picked(c, s) = 0.0;
        }
        ns = ns - s;
        firsts = first_samp;
    } else
        s = 0;
    /*
       * There is possibly nothing to do
       */
    if (picks) {
        for (c = 0, need_some = false; c < nrow; c++) {
            if ((*picks)[c] >= 0) {
                need_some = true;
                break;
            }
        }
        if (!need_some)
            return OK;
    }
    /*
       * Have to to the hard work
       */
    // s continues after any leading zero padding (MNE-C reset it here and overwrote the padding).
    for (k = 0, this_buf = bufs.data(); k < static_cast<int>(bufs.size()); k++, this_buf++) {
        if (this_buf->lasts >= firsts) {
            start = firsts - this_buf->firsts;
            if (start < 0)
                start = 0;
            if (this_buf->is_skip) {
                for (p = start; p < this_buf->ns && ns > 0; p++, ns--, s++) {
                    if (picks) {
                        for (c = 0; c < nrow; c++)
                            if ((*picks)[c] >= 0)
                                picked(c, s) = 0.0;
                    } else {
                        for (c = 0; c < info.nchan; c++)
                            picked(c, s) = 0.0;
                    }
                }
            } else {
                /*
             * Load the buffer
             */
                if (load_one_buffer(this_buf) != OK)
                    return FAIL;
                ns2 = s2 = 0;
                if (picks) {
                    for (c = 0; c < nrow; c++) {
                        if ((*picks)[c] >= 0) {
                            for (p = start, s2 = s, ns2 = ns; p < this_buf->ns && ns2 > 0; p++, ns2--, s2++)
                                picked(c, s2) = this_buf->vals((*picks)[c], p);
                        }
                    }
                } else {
                    for (c = 0; c < info.nchan; c++)
                        for (p = start, s2 = s, ns2 = ns; p < this_buf->ns && ns2 > 0; p++, ns2--, s2++)
                            picked(c, s2) = this_buf->vals(c, p);
                }
                s = s2;
                ns = ns2;
            }
            if (ns == 0)
                break;
        }
    }
    /*
       * Extend with the last available sample or zero if the request is beyond the data
       */
    if (s > 0) {
        fills = s - 1;
        for (; ns > 0; ns--, s++) {
            if (picks)
                for (c = 0; c < nrow; c++)
                    picked(c, s) = picked(c, fills);
            else
                for (c = 0; c < info.nchan; c++)
                    picked(c, s) = picked(c, fills);
        }
    } else {
        for (; ns > 0; ns--, s++) {
            if (picks)
                for (c = 0; c < nrow; c++)
                    picked(c, s) = 0;
            else
                for (c = 0; c < info.nchan; c++)
                    picked(c, s) = 0;
        }
    }
    return OK;
}

//=============================================================================================================

int FilteredRawReader::pick_data_proj(const Eigen::VectorXi* picks, int firsts, Eigen::Ref<RowMajorMatrixXf> picked)
/*
     * Data from a set of channels, apply projection
     */
{
    const int nrow = picks ? static_cast<int>(picks->size()) : info.nchan;
    if (picked.rows() != nrow) {
        mne::Log::warning("{}: the buffer has {} rows for {} channels", __func__, picked.rows(), nrow);
        return FAIL;
    }
    int ns = static_cast<int>(picked.cols());
    int k, s, p, start, c, fills;
    Buffer* this_buf;
    RowMajorMatrixXf* values;

    if (proj.size() == 0)
        return pick_data(picks, firsts, picked);
    if (proj.rows() != info.nchan || proj.cols() != info.nchan) {
        mne::Log::critical("Data vector size does not match projection operator");
        return FAIL;
    }
    if (picks && !projects_picked(*picks))
        return pick_data(picks, firsts, picked);

    if (firsts < first_samp) {
        for (s = 0, p = firsts; p < first_samp; s++, p++) {
            if (picks)
                for (c = 0; c < nrow; c++)
                    picked(c, s) = 0.0;
            else
                for (c = 0; c < info.nchan; c++)
                    picked(c, s) = 0.0;
        }
        ns = ns - s;
        firsts = first_samp;
    } else
        s = 0;
    Eigen::VectorXf pvalues(info.nchan);
    for (k = 0, this_buf = bufs.data(); k < static_cast<int>(bufs.size()); k++, this_buf++) {
        if (this_buf->lasts >= firsts) {
            start = firsts - this_buf->firsts;
            if (start < 0)
                start = 0;
            if (this_buf->is_skip) {
                for (p = start; p < this_buf->ns && ns > 0; p++, ns--, s++) {
                    if (picks) {
                        for (c = 0; c < nrow; c++)
                            if ((*picks)[c] >= 0)
                                picked(c, s) = 0.0;
                    } else {
                        for (c = 0; c < info.nchan; c++)
                            picked(c, s) = 0.0;
                    }
                }
            } else {
                /*
             * Load the buffer
             */
                if (load_one_buffer(this_buf) != OK)
                    return FAIL;
                /*
             * Apply projection
             */
                values = &this_buf->vals;
                for (p = start; p < this_buf->ns && ns > 0; p++, ns--, s++) {
                    for (c = 0; c < info.nchan; c++)
                        pvalues[c] = (*values)(c, p);
                    pvalues = (proj * pvalues.cast<double>()).cast<float>();
                    if (picks) {
                        for (c = 0; c < nrow; c++) {
                            if ((*picks)[c] >= 0)
                                picked(c, s) = pvalues[(*picks)[c]];
                        }
                    } else {
                        for (c = 0; c < info.nchan; c++) {
                            picked(c, s) = pvalues[c];
                        }
                    }
                }
            }
            if (ns == 0)
                break;
        }
    }

    /*
       * Extend with the last available sample or zero if the request is beyond the data
       */
    if (s > 0) {
        fills = s - 1;
        for (; ns > 0; ns--, s++) {
            if (picks)
                for (c = 0; c < nrow; c++)
                    picked(c, s) = picked(c, fills);
            else
                for (c = 0; c < info.nchan; c++)
                    picked(c, s) = picked(c, fills);
        }
    } else {
        for (; ns > 0; ns--, s++) {
            if (picks)
                for (c = 0; c < nrow; c++)
                    picked(c, s) = 0;
            else
                for (c = 0; c < info.nchan; c++)
                    picked(c, s) = 0;
        }
    }
    return OK;
}

//=============================================================================================================

int FilteredRawReader::load_one_filt_buf(Buffer* buf)
/*
     * Load and filter one buffer
     */
{
    int k;
    int res;

    if (buf->vals.size() == 0) {
        buf->valid = false;
        filt_ring->allocate(buf->nchan, buf->ns, &buf->vals);
    }
    if (buf->valid)
        return OK;

    for (k = 0; k < buf->nchan; k++)
        buf->ch_filtered[k] = false;

    res = pick_data_proj(nullptr, buf->firsts + filter->taper_size, buf->vals.middleCols(filter->taper_size, buf->ns - 2 * filter->taper_size));

#ifdef DEBUG
    if (res == OK)
        mne::Log::debug("Loaded filtered buffer {}...{} {} {} last = {}\n", buf->firsts, buf->lasts, buf->lasts - buf->firsts + 1, buf->ns, first_samp + nsamp);
#endif
    buf->valid = res == OK;
    return res;
}

//=============================================================================================================

int FilteredRawReader::pick_data_filt(const Eigen::VectorXi* picks, int firsts, Eigen::Ref<RowMajorMatrixXf> picked)
/*
     * Data for a selection (filtered and picked)
     */
{
    const int nrow = picks ? static_cast<int>(picks->size()) : info.nchan;
    if (picked.rows() != nrow) {
        mne::Log::warning("{}: the buffer has {} rows for {} channels", __func__, picked.rows(), nrow);
        return FAIL;
    }
    int ns = static_cast<int>(picked.cols());
    int k, s, bs, c;
    int bs1, s1, s2, lasts;
    [[maybe_unused]] int bs2; // only reported in DEBUG builds
    Buffer* this_buf;
    float* values;
    Eigen::VectorXf dc;
    float dc_offset;
    int filter_was;

    if (!filter->filter_on)
        return pick_data_proj(picks, firsts, picked);

    if (picks) {
        for (s = 0; s < ns; s++)
            for (c = 0; c < nrow; c++)
                picked(c, s) = 0.0;
    } else {
        for (s = 0; s < ns; s++)
            for (c = 0; c < info.nchan; c++)
                picked(c, s) = 0.0;
    }
    lasts = firsts + ns - 1;
    /*
       * Take into account the initial dc offset (project)
       */
    if (first_sample_val.size() > 0) {
        dc = first_sample_val;
        if (proj.size() > 0) {
            if (proj.cols() != dc.size())
                return FAIL;
            dc = (proj * dc.cast<double>()).cast<float>();
        }
    }
    filter_was = filter->filter_on;
    /*
       * Find the first buffer to consider
       */
    for (k = 0, this_buf = filt_bufs.data(); k < static_cast<int>(filt_bufs.size()); k++, this_buf++) {
        if (this_buf->lasts >= firsts)
            break;
    }
    for (; k < static_cast<int>(filt_bufs.size()) && this_buf->firsts <= lasts; k++, this_buf++) {
#ifdef DEBUG
        mne::Log::debug("this_buf ({}): {}..{}\n", k, this_buf->firsts, this_buf->lasts);
#endif
        /*
         * Load the buffer first and apply projection
         */
        if (load_one_filt_buf(this_buf) != OK)
            return FAIL;
        /*
         * Then filter all relevant channels (not stimuli)
         */
        if (picks) {
            for (c = 0; c < nrow; c++) {
                if ((*picks)[c] >= 0) {
                    if (!this_buf->ch_filtered[(*picks)[c]]) {
                        /*
                 * Do not filter stimulus channels
                 */
                        dc_offset = 0.0;
                        if (info.chs[(*picks)[c]].kind == FIFFV_STIM_CH)
                            filter->filter_on = false;
                        else if (dc.size() > 0)
                            dc_offset = dc[(*picks)[c]];
                        if (mne_apply_filter(*filter, filter_data.get(), this_buf->vals.row((*picks)[c]).data(), this_buf->ns, true,
                                             dc_offset, info.chs[(*picks)[c]].kind) != OK) {
                            filter->filter_on = filter_was;
                            return FAIL;
                        }
                        this_buf->ch_filtered[(*picks)[c]] = true;
                        filter->filter_on = filter_was;
                    }
                }
            }
        } else {
            /*
           * Simply filter all channels if there is no selection
           */
            for (c = 0; c < info.nchan; c++) {
                if (!this_buf->ch_filtered[c]) {
                    /*
               * Do not filter stimulus channels
               */
                    dc_offset = 0.0;
                    if (info.chs[c].kind == FIFFV_STIM_CH)
                        filter->filter_on = false;
                    else if (dc.size() > 0)
                        dc_offset = dc[c];
                    if (mne_apply_filter(*filter, filter_data.get(), this_buf->vals.row(c).data(), this_buf->ns, true,
                                         dc_offset, info.chs[c].kind) != OK) {
                        filter->filter_on = filter_was;
                        return FAIL;
                    }
                    this_buf->ch_filtered[c] = true;
                    filter->filter_on = filter_was;
                }
            }
        }
        /*
         * Decide the picking limits
         */
        if (firsts >= this_buf->firsts) {
            bs1 = firsts - this_buf->firsts;
            s1 = 0;
        } else {
            bs1 = 0;
            s1 = this_buf->firsts - firsts;
        }
        if (lasts >= this_buf->lasts) {
            bs2 = this_buf->ns;
            s2 = this_buf->lasts - lasts + ns;
        } else {
            bs2 = lasts - this_buf->lasts + this_buf->ns;
            s2 = ns;
        }
#ifdef DEBUG
        mne::Log::debug("buf  : {}..{} {}\n", bs1, bs2, bs2 - bs1);
        mne::Log::debug("dest : {}..{} {}\n", s1, s2, s2 - s1);
#endif
        /*
         * Then pick data from all relevant channels
         */
        if (picks) {
            for (c = 0; c < nrow; c++) {
                if ((*picks)[c] >= 0) {
                    values = this_buf->vals.row((*picks)[c]).data();
                    for (s = s1, bs = bs1; s < s2; s++, bs++)
                        picked(c, s) += values[bs];
                }
            }
        } else {
            for (c = 0; c < info.nchan; c++) {
                values = this_buf->vals.row(c).data();
                for (s = s1, bs = bs1; s < s2; s++, bs++)
                    picked(c, s) += values[bs];
            }
        }
    }
    return OK;
}

//=============================================================================================================

FilteredRawReader* FilteredRawReader::open_file(const std::filesystem::path& name,
                                                int omit_skip,
                                                int allow_maxshield,
                                                const DipoleFitFilterSettings& filter)
/*
     * Open a raw data file
     */
{
    std::unique_ptr<FilteredRawReader> data;

    auto stream = std::make_unique<FIFFStream>(name);

    std::optional<FIFFTag> t_pTag;
    int k, nbuf;
    int current_dir0 = 0;

    /*
       * The raw data block and the measurement info
       */
    if (!stream->open())
        return nullptr;
    bool maxshield_data = false;
    std::shared_ptr<FIFFDirNode> rawNode = find_raw(stream->dirtree());
    if ((!rawNode || rawNode->empty()) && allow_maxshield) {
        rawNode = find_maxshield(stream->dirtree());
        maxshield_data = true;
    }
    if (!rawNode || rawNode->empty()) {
        mne::Log::critical("No raw data in this file.");
        return nullptr;
    }
    Info info;
    std::shared_ptr<FIFFDirNode> infoNode;
    if (!stream->read_meas_info(stream->dirtree(), info, infoNode)) {
        mne::Log::critical("Meas. info not found!");
        return nullptr;
    }
    const int buf_size = buffer_size(rawNode->dir, info.nchan);
    if (buf_size <= 0)
        return nullptr;

    for (k = 0; k < info.nchan; k++) {
        ChannelInfo& ch = info.chs[k];
        if (mne::same_channel(ch.ch_name, DEFAULT_TRIGGER_CH)) {
            if (std::fabs(1.0 - ch.range) > 1e-5) {
                ch.range = 1.0;
                mne::Log::info("{} range set to {:f}\n", DEFAULT_TRIGGER_CH, ch.range);
            }
        }
        /*
         * Take care of the nonzero unit multiplier
         */
        if (ch.unit_mul != 0) {
            ch.cal = pow(10.0, static_cast<double>(ch.unit_mul)) * ch.cal;
            mne::Log::info("Ch {} unit multiplier {} -> 0\n", ch.ch_name, ch.unit_mul);
            ch.unit_mul = 0;
        }
    }

    data = std::make_unique<FilteredRawReader>();
    data->raw_dir = rawNode->dir;
    data->buf_size = buf_size;
    data->maxshield_data = maxshield_data;
    data->filename = utf8_from_path(name);
    data->stream = std::move(stream);
    data->info = info;
    /*
       * Add the channel name list
       */
    data->ch_names.clear();
    for (int i = 0; i < data->info.nchan; i++)
        data->ch_names.push_back(data->info.chs[i].ch_name);
    if (static_cast<int>(data->ch_names.size()) != data->info.nchan) {
        mne::Log::critical("Channel names were not translated correctly into a name list");
        return nullptr;
    }
    /*
       * SSS data
       */
    data->sss = SSSInfo::read(name);
    if (data->sss && data->sss->job != FIFFV_SSS_JOB_NOTHING && data->sss->comp_info.size() > 0) {
        mne::Log::info("SSS data read from {} :\n", data->filename);
        std::ostringstream report;
        data->sss->print(report);
        mne::Log::info("{}", report.str());
    } else {
        mne::Log::info("No SSS data in {}\n", data->filename);
        data->sss.reset();
    }
    /*
       * Buffers
       */
    const std::vector<FIFFDirEntry>& dir0 = data->raw_dir;
    /*
       * Take into account the first sample
       */
    if (dir0[current_dir0].kind == FIFF_FIRST_SAMPLE) {
        if (t_pTag = data->stream->read_tag(dir0[current_dir0].pos); !t_pTag)
            return nullptr;
        data->first_samp = *t_pTag->to_int();
        current_dir0++;
    }
    if (dir0[current_dir0].kind == FIFF_DATA_SKIP) {
        int nsamp_skip;
        if (t_pTag = data->stream->read_tag(dir0[current_dir0].pos); !t_pTag)
            return nullptr;
        nsamp_skip = data->buf_size * (*t_pTag->to_int());
        mne::Log::info("Data skip of {} samples in the beginning\n", nsamp_skip);
        current_dir0++;
        if (dir0[current_dir0].kind == FIFF_FIRST_SAMPLE) {
            if (t_pTag = data->stream->read_tag(dir0[current_dir0].pos); !t_pTag)
                return nullptr;
            data->first_samp += *t_pTag->to_int();
            current_dir0++;
        }
        if (omit_skip) {
            data->omit_samp = data->first_samp + nsamp_skip;
            data->omit_samp_old = nsamp_skip;
            data->first_samp = 0;
        } else {
            data->first_samp = data->first_samp + nsamp_skip;
        }
    } else if (omit_skip) {
        data->omit_samp = data->first_samp;
        data->first_samp = 0;
    }
#ifdef DEBUG
    mne::Log::info("data->first_samp = {}\n", data->first_samp);
#endif
    /*
       * Figure out the buffers
       */
    for (k = current_dir0, nbuf = 0; k < static_cast<int>(dir0.size()); k++)
        if (dir0[k].kind == FIFF_DATA_BUFFER ||
            dir0[k].kind == FIFF_DATA_SKIP)
            nbuf++;
    data->bufs.resize(nbuf);

    for (k = current_dir0, nbuf = 0; k < static_cast<int>(dir0.size()); k++)
        if (dir0[k].kind == FIFF_DATA_BUFFER ||
            dir0[k].kind == FIFF_DATA_SKIP) {
            data->bufs[nbuf].ns = 0;
            data->bufs[nbuf].ent = dir0[k];
            data->bufs[nbuf].nchan = data->info.nchan;
            data->bufs[nbuf].is_skip = dir0[k].kind == FIFF_DATA_SKIP;
            data->bufs[nbuf].valid = false;
            nbuf++;
        }
    data->nsamp = 0;
    for (k = 0; k < nbuf; k++) {
        const FIFFDirEntry& dir = data->bufs[k].ent;
        if (dir.kind == FIFF_DATA_BUFFER) {
            if (dir.type == FIFFT_DAU_PACK16 || dir.type == FIFFT_SHORT)
                data->bufs[k].ns = static_cast<int>(dir.size / (data->info.nchan * sizeof(fiff_dau_pack16_t)));
            else if (dir.type == FIFFT_FLOAT)
                data->bufs[k].ns = static_cast<int>(dir.size / (data->info.nchan * sizeof(fiff_float_t)));
            else if (dir.type == FIFFT_INT)
                data->bufs[k].ns = static_cast<int>(dir.size / (data->info.nchan * sizeof(fiff_int_t)));
            else if (dir.type == FIFFT_DOUBLE)
                data->bufs[k].ns = static_cast<int>(dir.size / (data->info.nchan * sizeof(double)));
            else {
                mne::Log::critical("We are not prepared to handle raw data type: {}", dir.type);
                return nullptr;
            }
        } else if (dir.kind == FIFF_DATA_SKIP) {
            if (t_pTag = data->stream->read_tag(dir.pos); !t_pTag)
                return nullptr;
            data->bufs[k].ns = data->buf_size * (*t_pTag->to_int());
        }
        data->bufs[k].firsts = k == 0 ? data->first_samp : data->bufs[k - 1].lasts + 1;
        data->bufs[k].lasts = data->bufs[k].firsts + data->bufs[k].ns - 1;
        data->nsamp += data->bufs[k].ns;
    }
    /*
       * Set up the first sample values
       */
    data->bad = Eigen::VectorXi::Zero(data->info.nchan);
    data->offsets = Eigen::VectorXf::Zero(data->info.nchan);
    /*
        * Th bad channel stuff
        */
    data->badlist = data->stream->read_bad_channels(data->stream->dirtree());
    for (const auto& bad_name : data->badlist) {
        for (k = 0; k < data->info.nchan; k++) {
            if (mne::iequals(data->info.chs[k].ch_name, bad_name)) {
                data->bad[k] = 1;
                break;
            }
        }
    }
    mne::Log::info("{} bad channels read from {}{}{}", data->badlist.size(), mne::utf8_from_path(name),
                   data->badlist.empty() ? "" : ": ", mne::join(data->badlist, " "));
    /*
       * Initialize the raw data buffers
       */
    nbuf = static_cast<int>(approx_ring_buf_size / (data->buf_size * static_cast<std::size_t>(data->info.nchan) * sizeof(float)));
    data->ring = std::make_unique<RawRingBuffer>(nbuf);
    /*
       * Initialize the filter buffers
       */
    data->filter = std::make_unique<DipoleFitFilterSettings>(filter);
    data->setup_filter_bufs();

    {
        RowMajorMatrixXf first(data->info.nchan, 1);
        if (data->pick_data(nullptr, data->first_samp, first) == FAIL)
            return nullptr;
        data->first_sample_val = first.col(0);
        mne::Log::info("Initial dc offsets determined\n");
    }
    mne::Log::info("Raw data file {}:\n", mne::utf8_from_path(name));
    mne::Log::info("\tnchan  = {}\n", data->info.nchan);
    mne::Log::info("\tnsamp  = {}\n", data->nsamp);
    mne::Log::info("\tsfreq  = {:<8.3f} Hz\n", data->info.sfreq);
    mne::Log::info("\tlength = {:<8.3f} sec\n", data->nsamp / data->info.sfreq);

    return data.release();
}

//=============================================================================================================
