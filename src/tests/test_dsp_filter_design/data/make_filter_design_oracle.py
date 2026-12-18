#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python / scipy oracle of the filter designer (test_dsp_filter_design).

filter_design_oracle.json holds, at the sampling frequency of the MNE sample data (600.614990234375 Hz) and at
1000 Hz, for every design family and band type:

designs
    the filter as MNE-Python and scipy design it: the FIR taps of mne.filter.create_filter(None, sfreq, l_freq, h_freq,
    filter_length, l_trans_bandwidth, h_trans_bandwidth, method="fir", phase, fir_window, fir_design); for the Kaiser
    window MNE-Python's _firwin_design with scipy's ("kaiser", beta) window (MNE-Python has no Kaiser window); the
    equiripple taps of scipy.signal.remez; the second-order sections and padlen of create_filter(method="iir",
    iir_params=dict(order, ftype, rp, rs, output="sos")) or, for the automatic order, of
    construct_iir_filter(dict(ftype, gpass, gstop, output="sos"), f_pass, f_stop) with the order and natural
    frequencies of scipy.signal.buttord / cheb1ord / cheb2ord / ellipord;
notches
    the kernel mne.filter.notch_filter(method="fir") applies (create_filter of the band-stops it builds) and the
    sections of scipy.signal.iirnotch;
    for both: the response as applied at FREQS (|H| of freqz / sosfreqz; squared for forward-backward and
    "zero-double") and the group delay (scipy.signal.group_delay, summed over the sections), and the characteristics
    as filter_characteristics() defines them, measured here with scipy: on 16385 frequencies from 0 to Nyquist and the
    exact band ends, the pass-band ripple, the stop-band attenuation and the group delay range over the pass bands;
    the -3 dB and -6 dB frequencies by scipy.optimize.brentq on the exact response; the largest pole radius
    (scipy.signal.sos2zpk);
raw
    sample_audvis_raw.fif cropped to its first 10 s, the channels PICKS, filtered by mne.io.Raw.filter and
    mne.io.Raw.notch_filter (and, for the IIR notch, mne.filter._iir_filter with the iirnotch sections), as the sum,
    sum of squares and every STRIDE-th sample of every row.

Run from this directory with the pinned reference environment (scripts/parity/reference_lock.json) and the MNE
sample data in resources/data/MNE-sample-data: python make_filter_design_oracle.py
"""

import json
import math
import sys
from pathlib import Path

import numpy as np
from scipy import optimize, signal

import mne
from mne import filter as mne_filter

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SAMPLE = HERE.parents[3] / "resources" / "data" / "MNE-sample-data"
RAW = SAMPLE / "MEG" / "sample" / "sample_audvis_raw.fif"
OUT = HERE / "filter_design_oracle.json"
PICKS = ["MEG 0113", "MEG 0111", "EEG 001"]
STRIDE = 5
GRID = 16385
SAMPLE_SFREQ = 600.614990234375
FREQS = [0.0, 0.5, 1.0, 2.0, 5.0, 8.0, 10.0, 12.0, 20.0, 30.0, 40.0, 45.0, 50.0, 55.0, 60.0, 100.0, 120.0, 200.0, 290.0]

DEFAULT = dict(family="fir_window", phase="zero", fir_design="firwin", window="hamming", kaiser_beta=5.0, length=0,
               l_trans_bandwidth=0.0, h_trans_bandwidth=0.0, passband_ripple=0.1, stopband_attenuation=60.0, order=4)
ORD = {"butter": signal.buttord, "cheby1": signal.cheb1ord, "cheby2": signal.cheb2ord, "ellip": signal.ellipord}


def num(value) -> float:
    return float(repr(float(value)))


def values(vector) -> list:
    return [num(v) for v in np.ravel(vector)]


def stats(data) -> dict:
    data = np.atleast_2d(data)
    return {
        "shape": list(data.shape),
        "sum": values(data.sum(axis=1)),
        "sum_squares": values((data ** 2).sum(axis=1)),
        "traces": [values(row[::STRIDE]) for row in data],
    }


def design(**changes) -> dict:
    out = dict(DEFAULT)
    out.update(changes)
    return out


# ---------------------------------------------------------------------------------------------------------------
# The band specification of filter_design.h, from the MNE-Python rules (_triage_filter_params)

def band_of(sfreq, l_freq, h_freq, d):
    nyq = sfreq / 2.0
    high, low = l_freq is not None, h_freq is not None

    def auto_low(f):
        return min(max(0.25 * f, 2.0), f)

    def auto_high(f):
        return min(max(0.25 * f, 2.0), nyq - f)

    iir_order = d["family"] not in ("fir_window", "fir_equiripple") and d["order"] > 0
    if d["family"] == "cheby2" and d["order"] > 0:
        # Wn of Chebyshev II is where the stop band begins; the pass band lies a transition further in
        if high and low and l_freq > h_freq:
            lower, upper = h_freq, l_freq
            t_lower = d["h_trans_bandwidth"] or auto_low(h_freq)
            t_upper = d["l_trans_bandwidth"] or auto_high(l_freq)
            return dict(band="bandstop", stopbands=[[lower, upper]],
                        passbands=[[0.0, max(lower - t_lower, 0.0)], [min(upper + t_upper, nyq), nyq]],
                        pass_edges=[lower, upper], trans=[t_lower, t_upper])
        if high and low:
            tl = d["l_trans_bandwidth"] or auto_low(l_freq)
            th = d["h_trans_bandwidth"] or auto_high(h_freq)
            a, b = l_freq + tl, h_freq - th
            if a > b:
                a = b = (l_freq + h_freq) / 2
            return dict(band="bandpass", stopbands=[[0.0, l_freq], [h_freq, nyq]], passbands=[[a, b]],
                        pass_edges=[l_freq, h_freq], trans=[tl, th])
        if high:
            tl = d["l_trans_bandwidth"] or auto_low(l_freq)
            return dict(band="highpass", stopbands=[[0.0, l_freq]], passbands=[[min(l_freq + tl, nyq), nyq]],
                        pass_edges=[l_freq], trans=[tl])
        th = d["h_trans_bandwidth"] or auto_high(h_freq)
        return dict(band="lowpass", stopbands=[[h_freq, nyq]], passbands=[[0.0, max(h_freq - th, 0.0)]],
                    pass_edges=[h_freq], trans=[th])
    if high and low and l_freq > h_freq:
        lower, upper = h_freq, l_freq
        t_lower = d["h_trans_bandwidth"] or auto_low(h_freq)
        t_upper = d["l_trans_bandwidth"] or auto_high(l_freq)
        if lower + t_lower > upper - t_upper:
            assert iir_order
            t_lower = t_upper = (upper - lower) / 2.0
        return dict(band="bandstop", passbands=[[0.0, lower], [upper, nyq]], stopbands=[[lower + t_lower, upper - t_upper]],
                    pass_edges=[lower, upper], stop_edges=[lower + t_lower, upper - t_upper], trans=[t_lower, t_upper])
    if high and low:
        tl = d["l_trans_bandwidth"] or auto_low(l_freq)
        th = d["h_trans_bandwidth"] or auto_high(h_freq)
        return dict(band="bandpass", passbands=[[l_freq, h_freq]], stopbands=[[0.0, l_freq - tl], [h_freq + th, nyq]],
                    pass_edges=[l_freq, h_freq], stop_edges=[l_freq - tl, h_freq + th], trans=[tl, th])
    if high:
        tl = d["l_trans_bandwidth"] or auto_low(l_freq)
        return dict(band="highpass", passbands=[[l_freq, nyq]], stopbands=[[0.0, l_freq - tl]], pass_edges=[l_freq],
                    stop_edges=[l_freq - tl], trans=[tl])
    th = d["h_trans_bandwidth"] or auto_high(h_freq)
    return dict(band="lowpass", passbands=[[0.0, h_freq]], stopbands=[[h_freq + th, nyq]], pass_edges=[h_freq],
                stop_edges=[h_freq + th], trans=[th])


# ---------------------------------------------------------------------------------------------------------------
# Designs

def kaiser_attenuation(beta):
    if beta <= 0:
        return 21.0
    if beta > 0.1102 * (50 - 8.7):
        return beta / 0.1102 + 8.7
    return optimize.brentq(lambda a: 0.5842 * (a - 21) ** 0.4 + 0.07886 * (a - 21) - beta, 21.0, 50.0, xtol=1e-14)


def fir_kaiser(sfreq, l_freq, h_freq, d, spec):
    """MNE-Python's create_filter FIR path with scipy's Kaiser window in its _firwin_design."""
    window = ("kaiser", d["kaiser_beta"])
    factor = (kaiser_attenuation(d["kaiser_beta"]) - 7.95) / 14.36
    mne_filter._length_factors[window] = factor
    nyq = sfreq / 2.0
    assert spec["band"] == "bandpass"
    s1, s2 = spec["stop_edges"]
    freq = [s1, l_freq, h_freq, s2]
    gain = [0, 1, 1, 0]
    if s2 != nyq:
        freq += [nyq]
        gain += [0]
    if s1 != 0:
        freq = [0] + freq
        gain = [0] + gain
    n = max(int(np.ceil(factor / min(spec["trans"]) * sfreq)), 1)
    n += (n - 1) % 2
    return mne_filter._firwin_design(n, np.array(freq) / nyq, np.array(gain), window, sfreq)


def fir_equiripple(sfreq, spec, d):
    ratio = 10 ** (d["passband_ripple"] / 20)
    dp = (ratio - 1) / (ratio + 1)
    ds = 10 ** (-d["stopband_attenuation"] / 20)
    n = d["length"]
    automatic = n <= 0
    if automatic:
        dw = 2 * np.pi * min(spec["trans"]) / sfreq
        n = int(math.ceil((-10 * math.log10(dp * ds) - 13) / (2.324 * dw))) + 1
    n = max(n, 3)
    n += (n - 1) % 2
    w = dp / ds
    nyq = sfreq / 2
    pe, se = spec["pass_edges"], spec["stop_edges"]
    if spec["band"] == "lowpass":
        bands, desired, weight = [0, pe[0], se[0], nyq], [1, 0], [1, w]
    elif spec["band"] == "highpass":
        bands, desired, weight = [0, se[0], pe[0], nyq], [0, 1], [w, 1]
    elif spec["band"] == "bandpass":
        bands, desired, weight = [0, se[0], pe[0], pe[1], se[1], nyq], [0, 1, 0], [w, 1, w]
    else:
        bands, desired, weight = [0, pe[0], se[0], se[1], pe[1], nyq], [1, 0, 1], [1, w, 1]
    h = signal.remez(n, bands, desired, weight=weight, fs=sfreq)
    # Kaiser's estimate is approximate: two taps more until both targets are met, at most twice the estimate
    limit = 2 * n
    while automatic and n < limit:
        c = characteristics(Applied(sfreq, "zero", fir=h), spec["passbands"], spec["stopbands"])
        if c["stopband_attenuation"] >= d["stopband_attenuation"] - 1e-9 and c["passband_ripple"] <= d["passband_ripple"] + 1e-9:
            break
        n += 2
        h = signal.remez(n, bands, desired, weight=weight, fs=sfreq)
    return h


def iir_design(sfreq, l_freq, h_freq, d, spec):
    nyq = sfreq / 2.0
    phase = "zero" if d["phase"] in ("zero", "zero-double") else "forward"
    ftype = d["family"]
    btype = spec["band"]
    if d["order"] > 0:
        params = dict(order=d["order"], ftype=ftype, output="sos")
        if ftype in ("cheby1", "ellip"):
            params["rp"] = d["passband_ripple"]
        if ftype in ("cheby2", "ellip"):
            params["rs"] = d["stopband_attenuation"]
        out = mne_filter.create_filter(None, sfreq, l_freq, h_freq, method="iir", iir_params=params, phase=phase,
                                       verbose="error")
        wn = spec["pass_edges"]
        order = d["order"]
    else:
        wp = [e / nyq for e in spec["pass_edges"]]
        ws = [e / nyq for e in spec["stop_edges"]]
        order, wn_rel = ORD[ftype](wp if len(wp) > 1 else wp[0], ws if len(ws) > 1 else ws[0], d["passband_ripple"],
                                   d["stopband_attenuation"])
        wn = list(np.atleast_1d(wn_rel) * nyq)
        params = dict(ftype=ftype, gpass=d["passband_ripple"], gstop=d["stopband_attenuation"], output="sos")
        f_pass = spec["pass_edges"] if len(spec["pass_edges"]) > 1 else spec["pass_edges"][0]
        f_stop = spec["stop_edges"] if len(spec["stop_edges"]) > 1 else spec["stop_edges"][0]
        out = mne_filter.construct_iir_filter(params, f_pass, f_stop, sfreq, btype, phase=phase, verbose="error")
    return out["sos"], int(out["padlen"]), int(order), [float(w) for w in wn]


# ---------------------------------------------------------------------------------------------------------------
# Responses and characteristics, as filter_characteristics() defines them

class Applied:
    """The filter as applied: FIR taps or sections, and the phase."""

    def __init__(self, sfreq, phase, fir=None, sos=None):
        self.sfreq, self.phase, self.fir, self.sos = sfreq, phase, fir, sos

    def h(self, f):
        f = np.atleast_1d(np.asarray(f, float))
        w = 2 * np.pi * f / self.sfreq
        if self.sos is not None:
            _, h = signal.sosfreqz(self.sos, worN=w)
            return np.abs(h) ** 2 if self.phase in ("zero", "zero-double") else h
        _, h = signal.freqz(self.fir, worN=w)
        return np.abs(h) ** 2 if self.phase == "zero-double" else h

    def magnitude(self, f):
        return np.abs(self.h(f))

    def delay(self, f):
        f = np.atleast_1d(np.asarray(f, float))
        if self.phase in ("zero", "zero-double"):
            return np.zeros_like(f)
        if self.sos is None:
            if self.phase == "linear":
                return np.full_like(f, (len(self.fir) - 1) / 2)
            return signal.group_delay((self.fir, [1.0]), w=f, fs=self.sfreq)[1]
        total = np.zeros_like(f)
        for section in self.sos:
            total += signal.group_delay((section[:3], section[3:]), w=f, fs=self.sfreq)[1]
        return total


def db(m):
    return 20 * np.log10(np.maximum(m, 1e-20))


def within(bands, f, tol):
    out = np.zeros(f.shape, bool)
    for a, b in bands:
        out |= (f >= a - tol) & (f <= b + tol)
    return out


def crossings(applied, grid, mag, level):
    out = []
    g = db(mag) - level
    for i in range(len(grid) - 1):
        if g[i] == 0:
            out.append(grid[i])
            continue
        if g[i] * g[i + 1] >= 0:
            continue
        out.append(optimize.brentq(lambda x: db(applied.magnitude(x))[0] - level, grid[i], grid[i + 1], xtol=1e-12,
                                   rtol=4 * np.finfo(float).eps))
    if g[-1] == 0:
        out.append(grid[-1])
    return out


def characteristics(applied, passbands, stopbands, notch_freqs=()):
    nyq = applied.sfreq / 2
    grid = np.array([i * (nyq / (GRID - 1)) for i in range(GRID)])
    grid[-1] = nyq
    mag = applied.magnitude(grid)
    delay = applied.delay(grid)
    tol = 1e-9 * nyq
    in_pass = within(passbands, grid, tol)
    in_stop = within(stopbands, grid, tol)
    ends_pass = np.array([e for band in passbands for e in band])
    ends_stop = np.array([e for band in stopbands for e in band])
    pass_db = np.r_[db(mag[in_pass]), db(applied.magnitude(ends_pass))]
    pass_delay = np.r_[delay[in_pass], applied.delay(ends_pass)]
    stop_db = np.r_[db(mag[in_stop]), db(applied.magnitude(ends_stop))]
    out = {
        "passband_ripple": num(pass_db.max() - pass_db.min()),
        "passband_deviation": num(max(abs(pass_db.max()), abs(pass_db.min()))),
        "stopband_attenuation": num(-stop_db.max()) if len(stop_db) else 0.0,
        "delay_min": num(pass_delay.min()),
        "delay_max": num(pass_delay.max()),
        "cutoff_3db": values(crossings(applied, grid, mag, -3.0)),
        "cutoff_6db": values(crossings(applied, grid, mag, -6.0)),
        "notch_attenuation": values([-db(applied.magnitude(f))[0] for f in notch_freqs]),
    }
    if applied.sos is not None:
        _, p, _ = signal.sos2zpk(applied.sos)
        out["max_pole_radius"] = num(np.abs(p).max())
    return out


# ---------------------------------------------------------------------------------------------------------------
# The cases

CASES = [
    # FIR, window method (mne.filter.create_filter)
    ("fir_hamming_bandpass", SAMPLE_SFREQ, 1.0, 40.0, design()),
    ("fir_hann_lowpass", 1000.0, None, 40.0, design(window="hann")),
    ("fir_blackman_highpass_linear", SAMPLE_SFREQ, 2.0, None, design(window="blackman", phase="linear")),
    ("fir_firwin2_bandstop_zero_double", 1000.0, 62.0, 58.0,
     design(fir_design="firwin2", phase="zero-double", l_trans_bandwidth=1.0, h_trans_bandwidth=1.0)),
    ("fir_kaiser_bandpass", SAMPLE_SFREQ, 1.0, 40.0, design(window="kaiser", kaiser_beta=8.6)),
    ("fir_hamming_lowpass_minimum", SAMPLE_SFREQ, None, 30.0, design(phase="minimum")),
    ("fir_hamming_highpass_minimum_half", 1000.0, 2.0, None, design(phase="minimum-half")),
    ("fir_firwin2_hann_lowpass_length", 1000.0, None, 100.0, design(fir_design="firwin2", window="hann", length=501)),
    ("fir_hamming_bandpass_transitions", 1000.0, 8.0, 12.0, design(l_trans_bandwidth=1.0, h_trans_bandwidth=2.0)),
    # FIR equiripple (scipy.signal.remez)
    ("equiripple_lowpass", SAMPLE_SFREQ, None, 40.0,
     design(family="fir_equiripple", h_trans_bandwidth=10.0, passband_ripple=0.1, stopband_attenuation=60.0)),
    ("equiripple_highpass", 1000.0, 1.0, None,
     design(family="fir_equiripple", l_trans_bandwidth=1.0, passband_ripple=0.1, stopband_attenuation=40.0)),
    ("equiripple_bandpass", SAMPLE_SFREQ, 8.0, 12.0,
     design(family="fir_equiripple", l_trans_bandwidth=2.0, h_trans_bandwidth=2.0, passband_ripple=0.2,
            stopband_attenuation=50.0)),
    ("equiripple_bandstop_linear", 1000.0, 55.0, 45.0,
     design(family="fir_equiripple", phase="linear", l_trans_bandwidth=2.0, h_trans_bandwidth=2.0,
            passband_ripple=0.1, stopband_attenuation=40.0)),
    # IIR of given order (mne.filter.create_filter(method="iir"))
    ("butter_bandpass", SAMPLE_SFREQ, 1.0, 40.0, design(family="butter", order=4)),
    ("cheby1_lowpass_forward", 1000.0, None, 40.0, design(family="cheby1", order=5, passband_ripple=0.5, phase="forward")),
    ("cheby2_highpass", SAMPLE_SFREQ, 1.0, None, design(family="cheby2", order=6, stopband_attenuation=50.0)),
    ("ellip_bandstop", 1000.0, 55.0, 45.0, design(family="ellip", order=4, passband_ripple=0.5, stopband_attenuation=60.0)),
    ("bessel_lowpass_forward", SAMPLE_SFREQ, None, 30.0, design(family="bessel", order=4, phase="forward")),
    ("bessel_bandpass", 1000.0, 2.0, 30.0, design(family="bessel", order=3)),
    ("butter_highpass_forward", 1000.0, 0.5, None, design(family="butter", order=2, phase="forward")),
    # IIR of the least order (construct_iir_filter with gpass and gstop)
    ("butter_auto_lowpass", SAMPLE_SFREQ, None, 40.0,
     design(family="butter", order=0, h_trans_bandwidth=10.0, passband_ripple=1.0, stopband_attenuation=40.0)),
    ("cheby1_auto_bandpass", 1000.0, 8.0, 12.0,
     design(family="cheby1", order=0, l_trans_bandwidth=2.0, h_trans_bandwidth=2.0, passband_ripple=0.5,
            stopband_attenuation=40.0)),
    ("cheby2_auto_bandstop", SAMPLE_SFREQ, 55.0, 45.0,
     design(family="cheby2", order=0, l_trans_bandwidth=2.0, h_trans_bandwidth=2.0, passband_ripple=1.0,
            stopband_attenuation=40.0)),
    ("ellip_auto_highpass", 1000.0, 1.0, None,
     design(family="ellip", order=0, l_trans_bandwidth=0.5, passband_ripple=0.5, stopband_attenuation=40.0)),
    ("butter_auto_bandstop", 1000.0, 55.0, 45.0,
     design(family="butter", order=0, l_trans_bandwidth=3.0, h_trans_bandwidth=3.0, passband_ripple=1.0,
            stopband_attenuation=30.0)),
    ("ellip_auto_bandstop", SAMPLE_SFREQ, 62.0, 58.0,
     design(family="ellip", order=0, l_trans_bandwidth=1.0, h_trans_bandwidth=1.0, passband_ripple=0.5,
            stopband_attenuation=50.0)),
]

NOTCH_DEFAULT = dict(method="fir", notch_width=0.0, trans_bandwidth=1.0, length=0, quality=30.0, phase="zero")
NOTCHES = [
    ("notch_fir_default", SAMPLE_SFREQ, [60.0, 120.0, 180.0], dict(NOTCH_DEFAULT)),
    ("notch_fir_width", 1000.0, [50.0, 100.0], dict(NOTCH_DEFAULT, notch_width=1.0, trans_bandwidth=2.0, phase="zero-double")),
    ("notch_iir", SAMPLE_SFREQ, [60.0, 120.0], dict(NOTCH_DEFAULT, method="iir")),
    ("notch_iir_forward", 1000.0, [50.0], dict(NOTCH_DEFAULT, method="iir", quality=20.0, phase="forward")),
]

# Raw.filter / Raw.notch_filter on the sample data: (name, l_freq, h_freq, design, (notch design, freqs))
RAW_CASES = [
    ("fir_default", 1.0, 40.0, design(), None),
    ("fir_blackman_minimum", 0.5, 30.0, design(window="blackman", phase="minimum"), None),
    ("fir_firwin2_zero_double", 1.0, 40.0, design(fir_design="firwin2", phase="zero-double"), None),
    ("iir_butter_zero", None, 40.0, design(family="butter", order=4), None),
    ("iir_cheby1_forward", 1.0, None, design(family="cheby1", order=2, passband_ripple=0.5, phase="forward"), None),
    ("iir_ellip_bandstop", 62.0, 58.0, design(family="ellip", order=2, passband_ripple=0.5, stopband_attenuation=40.0), None),
    ("notch_fir", None, None, None, (dict(NOTCH_DEFAULT), [60.0, 120.0, 180.0])),
    ("bandpass_and_notch", 1.0, 40.0, design(), (dict(NOTCH_DEFAULT), [60.0, 120.0, 180.0])),
    ("notch_iir", None, None, None, (dict(NOTCH_DEFAULT, method="iir"), [60.0, 120.0])),
]


def band_case(name, sfreq, l_freq, h_freq, d):
    spec = band_of(sfreq, l_freq, h_freq, d)
    entry = {"name": name, "sfreq": sfreq, "l_freq": l_freq or 0.0, "h_freq": h_freq or 0.0, "design": d,
             "band": spec["band"], "passbands": spec["passbands"], "stopbands": spec["stopbands"]}
    if d["family"] in ("fir_window", "fir_equiripple"):
        if d["family"] == "fir_equiripple":
            h = fir_equiripple(sfreq, spec, d)
        elif d["window"] == "kaiser":
            h = fir_kaiser(sfreq, l_freq, h_freq, d, spec)
        else:
            h = mne_filter.create_filter(None, sfreq, l_freq, h_freq, filter_length=d["length"] or "auto",
                                         l_trans_bandwidth=d["l_trans_bandwidth"] or "auto",
                                         h_trans_bandwidth=d["h_trans_bandwidth"] or "auto", method="fir",
                                         phase=d["phase"], fir_window=d["window"], fir_design=d["fir_design"],
                                         verbose="error")
        entry["fir"] = values(h)
        applied = Applied(sfreq, d["phase"], fir=np.asarray(h))
    else:
        sos, padlen, order, wn = iir_design(sfreq, l_freq, h_freq, d, spec)
        entry.update(sos=[values(s) for s in sos], padlen=padlen, order=order, wn=values(wn))
        applied = Applied(sfreq, d["phase"], sos=sos)
    entry["response"] = values(applied.magnitude(FREQS))
    entry["delay"] = values(applied.delay(FREQS))
    entry["characteristics"] = characteristics(applied, spec["passbands"], spec["stopbands"])
    return entry


def notch_case(name, sfreq, freqs, nd):
    nyq = sfreq / 2
    entry = {"name": name, "sfreq": sfreq, "freqs": freqs, "notch": nd}
    if nd["method"] == "fir":
        widths = [nd["notch_width"] or f / 200 for f in freqs]
        tb2 = nd["trans_bandwidth"] / 2
        lows = [f - w / 2 - tb2 for f, w in zip(freqs, widths)]
        highs = [f + w / 2 + tb2 for f, w in zip(freqs, widths)]
        # The kernel notch_filter applies: create_filter of the band-stops it builds
        h = mne_filter.create_filter(None, sfreq, highs, lows, filter_length=nd["length"] or "auto",
                                     l_trans_bandwidth=tb2, h_trans_bandwidth=tb2, method="fir", phase=nd["phase"],
                                     fir_window="hamming", fir_design="firwin", verbose="error")
        entry["fir"] = values(h)
        applied = Applied(sfreq, nd["phase"], fir=np.asarray(h))
        stopbands = [[f - w / 2, f + w / 2] for f, w in zip(freqs, widths)]
        gaps = sorted(zip(lows, highs))
    else:
        sos = np.array([np.r_[b, a] for b, a in (signal.iirnotch(f, nd["quality"], fs=sfreq) for f in freqs)])
        padlen = int(mne_filter.estimate_ringing_samples(sos))
        entry.update(sos=[values(s) for s in sos], padlen=padlen)
        applied = Applied(sfreq, nd["phase"], sos=sos)
        stopbands = [[f, f] for f in freqs]
        gaps = sorted((max(f - f / nd["quality"], 0), min(f + f / nd["quality"], nyq)) for f in freqs)
    passbands, start = [], 0.0
    for a, b in gaps:
        if a > start:
            passbands.append([start, a])
        start = max(start, b)
    if start < nyq:
        passbands.append([start, nyq])
    entry["passbands"], entry["stopbands"] = passbands, stopbands
    entry["response"] = values(applied.magnitude(FREQS))
    entry["delay"] = values(applied.delay(FREQS))
    entry["characteristics"] = characteristics(applied, passbands, stopbands, freqs)
    return entry


def raw_filter(raw, l_freq, h_freq, d):
    if d["family"] in ("fir_window", "fir_equiripple"):
        raw.filter(l_freq, h_freq, picks=PICKS, method="fir", phase=d["phase"], fir_window=d["window"],
                   fir_design=d["fir_design"], verbose="error")
        return
    params = dict(order=d["order"], ftype=d["family"], output="sos")
    if d["family"] in ("cheby1", "ellip"):
        params["rp"] = d["passband_ripple"]
    if d["family"] in ("cheby2", "ellip"):
        params["rs"] = d["stopband_attenuation"]
    raw.filter(l_freq, h_freq, picks=PICKS, method="iir", iir_params=params,
               phase="zero" if d["phase"] != "forward" else "forward", verbose="error")


def raw_notch(raw, nd, freqs):
    if nd["method"] == "fir":
        raw.notch_filter(freqs, picks=PICKS, method="fir", notch_widths=nd["notch_width"] or None,
                         trans_bandwidth=nd["trans_bandwidth"], phase=nd["phase"], verbose="error")
        return
    # MNE-Python has no iirnotch: its IIR application (_iir_filter) with the iirnotch sections
    sos = np.array([np.r_[b, a] for b, a in (signal.iirnotch(f, nd["quality"], fs=raw.info["sfreq"]) for f in freqs)])
    params = mne_filter.construct_iir_filter(dict(sos=sos), verbose="error")
    picks = [raw.ch_names.index(p) for p in PICKS]
    raw._data[picks] = mne_filter._iir_filter(raw._data[picks], params, None, None, True,
                                              "zero" if nd["phase"] != "forward" else "forward")


def main() -> None:
    raw = mne.io.read_raw_fif(RAW, verbose="error")
    raw.crop(tmax=10).load_data()
    raw.pick(PICKS)
    sfreq = raw.info["sfreq"]
    assert sfreq == SAMPLE_SFREQ
    oracle = {
        "mne": mne.__version__,
        "grid": GRID,
        "freqs": FREQS,
        "designs": [band_case(*case) for case in CASES],
        "notches": [notch_case(*case) for case in NOTCHES],
        "raw": {"first_samp": int(raw.first_samp), "n_times": int(raw.n_times), "sfreq": sfreq, "picks": PICKS,
                "stride": STRIDE, "cases": []},
    }
    for name, l_freq, h_freq, d, notch in RAW_CASES:
        filtered = raw.copy()
        if d is not None:
            raw_filter(filtered, l_freq, h_freq, d)
        if notch is not None:
            raw_notch(filtered, *notch)
        oracle["raw"]["cases"].append({"name": name, "l_freq": l_freq or 0.0, "h_freq": h_freq or 0.0, "design": d,
                                       "notch": None if notch is None else {"design": notch[0], "freqs": notch[1]},
                                       "filtered": stats(filtered.get_data(picks=PICKS))})
    OUT.write_text(json.dumps(oracle, separators=(",", ":")) + "\n")
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
