#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the HDF5 fixtures of test_io_hdf5 with h5py and h5io, and the oracle of what h5py reads from them.

The fixtures cover what MNE-CPP's HDF5 reader supports (TASK 29, T29.1):

* ``h5py_types_<libver>.h5``     every datatype: fixed-point of 1-8 bytes signed and unsigned in both byte orders,
  floating point of 2, 4 and 8 bytes in both byte orders, complex numbers (h5py's compound {r, i}), bool (h5py's
  enum), enums, fixed-length and variable-length strings, compounds with array members, opaque, object references,
  variable-length sequences; scalar, null and simple dataspaces; the same types as attributes.
* ``h5py_layouts_<libver>.h5``   compact, contiguous and chunked layouts, with deflate, shuffle and Fletcher-32,
  partial edge chunks, unallocated chunks read as the fill value, and the chunk indexes HDF5 picks: the v1 B-tree
  (libver earliest) and the single-chunk, fixed-array (paged and not), extensible-array and v2 B-tree indexes
  (libver latest).
* ``signals_short.h5``, ``signals_paged.h5``  the same channel-by-sample selection in different chunk indexes,
  checked directly in test_io_hdf5 rather than expanding the sparse recording into hdf5_oracle.json.
* ``h5py_groups_<libver>.h5``    nested groups, a group of 300 links (a multi-level symbol table, or dense link
  storage in a fractal heap and v2 B-tree), many and large attributes (dense attribute storage), soft and hard
  links, creation-order tracking.
* ``h5py_scaleoffset.h5``        HDF5's scale-offset filter (as NIRx writes SNIRF files): floating point of 4 and 8
  bytes with D-scaling (positive and zero scale factors, with and without a fill value, constant chunks),
  integers of 1-8 bytes signed and unsigned in both byte orders with automatic and given bit counts, and
  scale-offset with shuffle and deflate.
* ``h5py_superblock_v1.h5``, ``h5py_superblock_v2.h5``, ``h5py_userblock.h5``  the other superblock versions and a
  file behind a 512-byte user block (``<libver>`` covers v0 and v3).
* ``h5io_objects.h5``, ``h5io_json.h5``  h5io's mapping of Python objects (dict, list, tuple, None, bool, int,
  float, str, datetime, date, timezone, ndarrays of every kind, numpy scalars, scipy.sparse csc/csr, JSON).

``hdf5_oracle.json`` holds, per file, the superblock version and per object (by path) its kind, its attributes and,
for a dataset, its value, layout, chunk shape and filters, as h5py reads them. Values are exact: integers as decimal
strings, floating-point numbers as the hexadecimal bits of their IEEE 754 binary64 value, strings and opaque data
as hexadecimal bytes.

``--verify`` reads the files MNE-CPP wrote (``mnecpp_*.h5``, written by test_io_hdf5 when
``MNE_CPP_HDF5_FIXTURE_DIR`` names this directory) with h5py and h5io and writes what they read to
``mnecpp_written_oracle.json``; test_io_hdf5 checks that MNE-CPP still writes these files byte for byte and that
h5py read the values MNE-CPP wrote.

Run from this directory with the pinned reference environment (h5py and h5io of reference_lock.json):

    python make_hdf5_fixtures.py            # the h5py and h5io fixtures and hdf5_oracle.json
    python make_hdf5_fixtures.py --verify   # mnecpp_written_oracle.json from the files MNE-CPP wrote
"""

import argparse
import datetime
import json
import struct
import sys
from pathlib import Path

import h5io
import h5py
import numpy as np
import scipy.sparse

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
LIBVERS = ("earliest", "latest")


# ---------------------------------------------------------------------------------------------------------------
# The oracle: what h5py reads, exactly.
# ---------------------------------------------------------------------------------------------------------------
def float_bits(value):
    return struct.pack(">d", float(value)).hex()


def describe_dtype(dt):
    """The kind of a numpy dtype as MNE-CPP's HDF5Value names it."""
    if h5py.check_string_dtype(dt) is not None:
        return "string"
    if h5py.check_vlen_dtype(dt) is not None:
        return "sequence"
    if h5py.check_ref_dtype(dt) is not None:
        return "reference"
    if h5py.check_enum_dtype(dt) is not None and dt != np.bool_:
        return "enum"
    kind = dt.kind
    return {"i": "integer", "u": "unsigned", "f": "float", "c": "complex", "b": "bool", "S": "string",
            "V": "compound" if dt.names else "opaque"}[kind]


def encode_elements(arr, dt, h5file):
    """The flat elements of an array (C order) in the oracle's exact encoding."""
    kind = describe_dtype(dt)
    flat = arr.reshape(-1) if arr.ndim else arr.reshape(1)
    if kind in ("integer", "unsigned", "enum"):
        return [str(int(v)) for v in flat]
    if kind == "float":
        return [float_bits(v) for v in flat]
    if kind == "complex":
        return [[float_bits(v.real), float_bits(v.imag)] for v in flat]
    if kind == "bool":
        return [bool(v) for v in flat]
    if kind == "string":
        return [(v if isinstance(v, bytes) else str(v).encode("utf-8")).hex() for v in flat]
    if kind == "opaque":
        return [bytes(v).hex() for v in flat]
    if kind == "reference":
        return [h5file[v].name if v else "" for v in flat]
    if kind == "sequence":
        base = h5py.check_vlen_dtype(dt)
        return [encode_value(np.asarray(v, dtype=base), h5file) for v in flat]
    raise TypeError(dt)


def encode_value(arr, h5file):
    """A numpy array (or h5py.Empty) as the oracle's value."""
    if isinstance(arr, h5py.Empty):
        return {"kind": describe_dtype(arr.dtype), "shape": None, "data": []}
    arr = np.asarray(arr)
    dt = arr.dtype
    value = {"kind": describe_dtype(dt), "shape": list(arr.shape)}
    if value["kind"] == "compound":
        value["fields"] = {name: encode_value(np.ascontiguousarray(arr[name]), h5file) for name in dt.names}
        value["names"] = list(dt.names)
        return value
    if value["kind"] == "enum":
        value["names"] = {k: int(v) for k, v in h5py.check_enum_dtype(dt).items()}
    value["data"] = encode_elements(arr, dt, h5file)
    return value


def describe_file(path):
    objects = {}
    with h5py.File(path, "r") as f:
        def attrs_of(obj):
            out = {}
            for name in sorted(obj.attrs):
                attr_id = obj.attrs.get_id(name)
                if attr_id.shape is None:
                    out[name] = encode_value(h5py.Empty(attr_id.dtype), f)
                else:
                    raw = np.empty(attr_id.shape, dtype=attr_id.dtype)
                    attr_id.read(raw)
                    out[name] = encode_value(raw, f)
            return out

        def visit(name, obj):
            entry = {"attrs": attrs_of(obj)}
            if isinstance(obj, h5py.Group):
                entry["kind"] = "group"
                entry["links"] = sorted(obj.keys())
            else:
                entry["kind"] = "dataset"
                entry["value"] = encode_value(h5py.Empty(obj.dtype) if obj.shape is None else obj[()], f)
                layout = obj.id.get_create_plist().get_layout()
                entry["layout"] = {h5py.h5d.COMPACT: "compact", h5py.h5d.CONTIGUOUS: "contiguous",
                                   h5py.h5d.CHUNKED: "chunked"}[layout]
                entry["chunks"] = list(obj.chunks) if obj.chunks else None
                entry["filters"] = [k for k, on in (("shuffle", obj.shuffle), ("deflate", obj.compression == "gzip"),
                                                    ("fletcher32", obj.fletcher32),
                                                    ("scaleoffset", obj.scaleoffset is not None)) if on]
            objects["/" + name if name else "/"] = entry

        visit("", f)
        f.visititems(lambda name, obj: visit(name, obj))
        if "groups" in f:
            link = f["groups"].get("soft", getlink=True)
            if isinstance(link, h5py.SoftLink):
                objects["/groups/soft"] = {"kind": "soft", "target": link.path}
    content = Path(path).read_bytes()
    offset = content.find(b"\x89HDF\r\n\x1a\n")
    return {"superblock": content[offset + 8], "superblock_offset": offset, "objects": objects}


def describe_h5io(obj):
    """What h5io.read_hdf5 returned, in the oracle's exact encoding."""
    if obj is None:
        return {"type": "None"}
    if isinstance(obj, np.generic):
        return {"type": "np_" + type(obj).__name__, "value": encode_value(np.asarray(obj).reshape(1), None)}
    if isinstance(obj, bool):
        return {"type": "bool", "value": obj}
    if isinstance(obj, int):
        return {"type": "int", "value": str(obj)}
    if isinstance(obj, float):
        return {"type": "float", "value": float_bits(obj)}
    if isinstance(obj, str):
        return {"type": "str", "value": obj.encode("utf-8").hex()}
    if isinstance(obj, datetime.datetime):
        return {"type": "datetime", "value": obj.isoformat()}
    if isinstance(obj, datetime.date):
        return {"type": "date", "value": obj.isoformat()}
    if isinstance(obj, datetime.timezone):
        return {"type": "timezone", "value": repr(obj)}
    if isinstance(obj, dict):
        return {"type": "dict", "items": [[k, describe_h5io(v)] for k, v in obj.items()]}
    if isinstance(obj, (list, tuple)):
        return {"type": type(obj).__name__, "elements": [describe_h5io(v) for v in obj]}
    if scipy.sparse.issparse(obj):
        return {"type": type(obj).__name__, "shape": [int(d) for d in obj.shape], "data": encode_value(obj.data, None),
                "indices": encode_value(obj.indices, None), "indptr": encode_value(obj.indptr, None)}
    if isinstance(obj, np.ndarray):
        if obj.dtype.kind == "T":
            return {"type": "ndarray", "value": {"kind": "string", "shape": list(obj.shape),
                                                 "data": [str(v).encode("utf-8").hex() for v in obj.reshape(-1)]}}
        return {"type": "ndarray", "value": encode_value(obj, None)}
    raise TypeError(type(obj))


def describe_h5io_file(path, title):
    return describe_h5io(h5io.read_hdf5(path, title=title, slash="replace"))


# ---------------------------------------------------------------------------------------------------------------
# The fixtures.
# ---------------------------------------------------------------------------------------------------------------
def all_types(f):
    """Datasets and attributes of every datatype MNE-CPP reads."""
    ints = {"int8": [-128, -1, 0, 1, 127], "int16": [-32768, -2, 0, 3, 32767],
            "int32": [-2**31, -5, 0, 7, 2**31 - 1], "int64": [-2**63, -9, 0, 11, 2**63 - 1],
            "uint8": [0, 1, 2, 254, 255], "uint16": [0, 3, 513, 65534, 65535],
            "uint32": [0, 5, 2**31, 2**32 - 2, 2**32 - 1], "uint64": [0, 7, 2**63, 2**64 - 2, 2**64 - 1]}
    for name, values in ints.items():
        f.create_dataset(f"int/{name}_le", data=np.array(values, dtype="<" + np.dtype(name).str[1:]))
        if np.dtype(name).itemsize > 1:
            f.create_dataset(f"int/{name}_be", data=np.array(values, dtype=">" + np.dtype(name).str[1:]))
    floats = [0.0, -0.0, 1.0, -2.5, 3.14159, 1e-30, 6.5e4, np.inf, -np.inf, np.nan]
    for size in (2, 4, 8):
        for order in "<>":
            with np.errstate(over="ignore", under="ignore"):
                values = np.array(floats, dtype=f"{order}f{size}")
            f.create_dataset(f"float/f{size}_{'le' if order == '<' else 'be'}", data=values)
    f.create_dataset("float/f8_denormal", data=np.array([5e-324, 2.2250738585072009e-308, -1e-310]))
    f.create_dataset("float/f4_denormal", data=np.array([1e-45, -1e-40], dtype="<f4"))
    f.create_dataset("float/f2_denormal", data=np.array([6e-8, -3e-5], dtype="<f2"))
    f.create_dataset("float/f8_2d", data=np.arange(12, dtype="f8").reshape(3, 4) / 7)
    f.create_dataset("int/i4_3d", data=np.arange(24, dtype="i4").reshape(2, 3, 4) - 12)
    f.create_dataset("complex/c8", data=np.array([1 + 2j, -3.5 - 0.25j, 0j], dtype="c8"))
    f.create_dataset("complex/c16", data=np.array([[1 + 2j, np.pi - 1j], [-0.0 + 0j, 1e300j]], dtype="c16"))
    f.create_dataset("bool", data=np.array([True, False, True, True]))
    colours = h5py.enum_dtype({"RED": 0, "GREEN": 1, "BLUE": 42}, basetype="i1")
    f.create_dataset("enum", data=np.array([0, 42, 1, 1], dtype="i1"), dtype=colours)
    f.create_dataset("string/fixed", data=np.array([b"abc", b"de", b"fghijklm", b""], dtype="S8"))
    f.create_dataset("string/vlen_utf8", data=np.array(["", "alpha", "\u00fcml\u00e4ut", "\u65e5\u672c"], dtype=object),
                     dtype=h5py.string_dtype("utf-8"))
    f.create_dataset("string/vlen_ascii", data=np.array([b"x", b"yz"], dtype=object), dtype=h5py.string_dtype("ascii"))
    f.create_dataset("string/scalar", data="a scalar string", dtype=h5py.string_dtype())
    record = np.dtype([("a", "<i4"), ("b", ">f8"), ("c", "S3"), ("d", "<f4", (3,)), ("e", "<u2")])
    f.create_dataset("compound", data=np.array([(1, 2.5, b"xy", (1, 2, 3), 7), (-4, -0.5, b"abc", (4.5, 5, 6), 65535)],
                                               dtype=record))
    f.create_dataset("opaque", data=np.array([b"\x00\x01\x02\x03", b"\xff\xfe\xfd\xfc"], dtype="V4"))
    f.create_dataset("sequence/int32", data=np.array([np.array([1, 2, 3], "i4"), np.array([], "i4"),
                                                      np.array([-7], "i4")], dtype=object),
                     dtype=h5py.vlen_dtype("i4"))
    f.create_dataset("sequence/float64", data=np.array([np.array([0.5]), np.linspace(0, 1, 5)], dtype=object),
                     dtype=h5py.vlen_dtype("f8"))
    f.create_dataset("scalar/int", data=np.int64(-42))
    f.create_dataset("scalar/float", data=np.float64(2.0 / 3.0))
    f.create_dataset("empty/null", data=h5py.Empty("f8"))
    f.create_dataset("empty/zero", data=np.zeros((0,), "f8"))
    f.create_dataset("empty/zero_2d", data=np.zeros((3, 0), "i2"))
    target = f["float/f8_2d"]
    refs = f.create_dataset("reference", shape=(3,), dtype=h5py.ref_dtype)
    refs[0] = target.ref
    refs[1] = f["int"].ref
    refs[2] = f["compound"].ref

    holder = f.create_dataset("attributes", data=np.int32(0))
    holder.attrs["int64"] = np.int64(-5)
    holder.attrs["uint16_be"] = np.array([1, 2, 65535], dtype=">u2")
    holder.attrs["float32"] = np.float32(1.5)
    holder.attrs["float64_2d"] = np.arange(6.0).reshape(2, 3)
    holder.attrs["complex"] = np.complex128(1 - 1j)
    holder.attrs["bool"] = np.bool_(True)
    holder.attrs["str_utf8"] = "\u00e9t\u00e9"
    holder.attrs["str_ascii"] = np.bytes_(b"ascii")
    holder.attrs["str_list"] = ["a", "bc", "def"]
    holder.attrs["empty"] = h5py.Empty("i4")
    holder.attrs.create("enum", np.array([1, 42], dtype="i1"), dtype=colours)
    holder.attrs["compound"] = np.array([(3, 4.0, b"z", (0, 0, 1), 2)], dtype=record)
    holder.attrs["reference"] = target.ref
    f.attrs["title"] = "MNE-CPP HDF5 types"
    f.attrs["version"] = np.array([3, 0, 0], dtype="u1")


def all_layouts(f):
    """Every layout, filter and chunk index."""
    data = np.arange(70, dtype="f8").reshape(10, 7) * 1.25 - 3
    dcpl = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
    dcpl.set_layout(h5py.h5d.COMPACT)
    space = h5py.h5s.create_simple((4, 3))
    compact = h5py.h5d.create(f.id, b"compact", h5py.h5t.NATIVE_DOUBLE, space, dcpl=dcpl)
    compact.write(h5py.h5s.ALL, h5py.h5s.ALL, np.arange(12, dtype="f8").reshape(4, 3))
    f.create_dataset("contiguous", data=data)
    f.create_dataset("chunked", data=data, chunks=(4, 3))
    f.create_dataset("deflate", data=data, chunks=(4, 3), compression="gzip", compression_opts=4)
    f.create_dataset("shuffle_deflate", data=data, chunks=(3, 7), compression="gzip", shuffle=True)
    f.create_dataset("fletcher32", data=data, chunks=(5, 5), fletcher32=True)
    f.create_dataset("all_filters", data=(data * 3).astype(">i2"), chunks=(2, 2), compression="gzip", shuffle=True,
                     fletcher32=True)
    f.create_dataset("single_chunk", data=data, chunks=(10, 7), compression="gzip")
    f.create_dataset("single_chunk_plain", data=data, chunks=(10, 7))
    resizable = f.create_dataset("extensible", data=data, chunks=(2, 7), maxshape=(None, 7), compression="gzip")
    resizable.resize((12, 7))
    resizable[10:] = -1.0
    f.create_dataset("btree2", data=data, chunks=(3, 3), maxshape=(None, None))
    # More than 1024 chunks page a fixed array; more than 244 reach the secondary blocks of an extensible array
    f.create_dataset("many_chunks", data=np.arange(1100, dtype="i4"), chunks=(1,))
    f.create_dataset("many_chunks_extensible", data=np.arange(700, dtype="i2"), chunks=(1,), maxshape=(None,))
    f.create_dataset("many_chunks_deflate", data=np.arange(300, dtype="f4"), chunks=(1,), compression="gzip")
    sparse = f.create_dataset("unallocated", shape=(9, 9), chunks=(3, 3), dtype="i4", fillvalue=-7)
    sparse[3:6, 3:6] = np.arange(9, dtype="i4").reshape(3, 3)
    f.create_dataset("unwritten_contiguous", shape=(4,), dtype="f8", fillvalue=0.5)
    f.create_dataset("strings_deflate", data=np.array(["one", "two", "", "four"], dtype=object),
                     dtype=h5py.string_dtype(), chunks=(2,), compression="gzip")
    record = np.dtype([("re", "<f8"), ("im", "<f8")])
    f.create_dataset("compound_chunked", data=np.array([(1, 2), (3, 4), (5, 6)], dtype=record), chunks=(2,))
    f.create_dataset("cube", data=np.arange(5 * 6 * 7, dtype="u2").reshape(5, 6, 7), chunks=(2, 4, 3),
                     compression="gzip")


def all_scaleoffset(f):
    rng = np.random.default_rng(29)
    values = rng.normal(0.5, 2.0, (40, 30))
    f.create_dataset("f8_d8", data=values, chunks=(21, 16), scaleoffset=8)
    f.create_dataset("f8_d3", data=values * 1e3, chunks=(40, 30), scaleoffset=3)
    f.create_dataset("f8_d0", data=values * 50, chunks=(10, 10), scaleoffset=0)
    f.create_dataset("f4_d4", data=values.astype("f4"), chunks=(20, 15), scaleoffset=4)
    f.create_dataset("f4_be_d2", data=values.astype(">f4"), chunks=(8, 30), scaleoffset=2)
    f.create_dataset("f8_be_d6", data=values.astype(">f8"), chunks=(40, 7), scaleoffset=6)
    filled = f.create_dataset("f8_fill_d5", shape=(40, 30), dtype="f8", chunks=(10, 10), scaleoffset=5,
                              fillvalue=-7.25)
    filled[:20] = values[:20]
    f.create_dataset("f8_constant", data=np.full((12, 5), 3.5), chunks=(6, 5), scaleoffset=4)
    for dt in ("u1", "i1", "<u2", ">i2", "<i4", ">u4", "<i8", ">u8"):
        info = np.iinfo(dt)
        data = rng.integers(max(info.min, -30000), min(info.max, 30000), (25, 9), endpoint=True).astype(dt)
        f.create_dataset(f"int_{np.dtype(dt).str.replace('<', 'le_').replace('>', 'be_').replace('|', '')}",
                         data=data, chunks=(10, 9), scaleoffset=True)
    f.create_dataset("int_given_bits", data=np.arange(60, dtype="i4").reshape(6, 10) % 13, chunks=(3, 10),
                     scaleoffset=4)
    f.create_dataset("int_full_range", data=np.array([np.iinfo("i8").min, 0, np.iinfo("i8").max] * 4, dtype="i8"),
                     chunks=(6,), scaleoffset=True)
    int_fill = f.create_dataset("int_fill", shape=(30,), dtype="i4", chunks=(10,), scaleoffset=True, fillvalue=-3)
    int_fill[:15] = np.arange(15) * 7 - 40
    f.create_dataset("so_shuffle_deflate", data=values, chunks=(20, 10), scaleoffset=6, shuffle=True,
                     compression="gzip")


def all_groups(f, libver):
    """Nested groups, large groups, many and large attributes, links."""
    g = f.create_group("groups")
    g.create_group("a/b/c").attrs["depth"] = np.int32(3)
    big = g.create_group("big")
    for i in range(300):
        big.create_dataset(f"key_{i:03d}", data=np.int32(i))
    attrs = g.create_group("many_attributes")
    for i in range(40):
        attrs.attrs[f"attr_{i:02d}"] = np.float64(i) / 4
    if libver == "latest":
        g.create_group("large_attribute").attrs["large"] = np.arange(8250, dtype="f8")
    g["hard"] = g["a/b"]
    g["soft"] = h5py.SoftLink("/groups/a/b/c")
    ordered = g.create_group("ordered", track_order=True)
    for name in ("zeta", "alpha", "mid"):
        ordered.create_dataset(name, data=np.float32(len(name)))
        ordered.attrs[name] = name


def set_istore_k(fcpl, k):
    """H5Pset_istore_k, which h5py does not wrap: a K other than 32 is what makes HDF5 write superblock version 1."""
    import ctypes
    import glob
    import os
    package = os.path.dirname(h5py.__file__)
    # The wheels bundle libhdf5 in h5py/.dylibs (macOS), h5py.libs (Linux) or next to the extension (Windows)
    libraries = [p for pattern in (".dylibs/libhdf5*", "../h5py.libs/libhdf5*", "hdf5*.dll")
                 for p in glob.glob(os.path.join(package, pattern))]
    libhdf5 = ctypes.CDLL(next(p for p in sorted(libraries) if "_hl" not in os.path.basename(p)))
    libhdf5.H5Pset_istore_k.argtypes = [ctypes.c_int64, ctypes.c_uint]
    if libhdf5.H5Pset_istore_k(fcpl.id, k) < 0:
        raise RuntimeError("H5Pset_istore_k failed")


def write_signal_fixtures():
    """A big-endian ADC burst with missing samples on both sides, across chunk boundaries."""
    burst = np.array([[31, -41, 51], [32, -42, 52]], dtype=">i2")
    with h5py.File(HERE / "signals_short.h5", "w", libver="latest") as f:
        f["adc"] = burst.dtype
        early = h5py.h5p.create(h5py.h5p.DATASET_CREATE)
        early.set_alloc_time(h5py.h5d.ALLOC_TIME_EARLY)
        for name, options in (("implicit", dict(dcpl=early)),
                              ("filtered", dict(maxshape=(None, None), compression="gzip", shuffle=True)),
                              ("append", dict(maxshape=(3, None)))):
            signals = f.create_dataset(name, (3, 7), dtype=f["adc"], fillvalue=-32768, chunks=(2, 4), **options)
            signals[1:, 3:6] = burst
    with h5py.File(HERE / "signals_paged.h5", "w", libver="latest") as f:
        signals = f.create_dataset("append", (3, 46000), dtype=burst.dtype, fillvalue=-32768,
                                   chunks=(1, 1), maxshape=(3, None))
        # Sample 45052 starts the next data block of the extensible array (two pages per block).
        signals[1:, 45051:45054] = burst


def write_h5py_fixtures():
    write_signal_fixtures()
    for libver in LIBVERS:
        with h5py.File(HERE / f"h5py_types_{libver}.h5", "w", libver=libver) as f:
            all_types(f)
        with h5py.File(HERE / f"h5py_layouts_{libver}.h5", "w", libver=libver) as f:
            all_layouts(f)
        with h5py.File(HERE / f"h5py_groups_{libver}.h5", "w", libver=libver) as f:
            all_groups(f, libver)
    with h5py.File(HERE / "h5py_scaleoffset.h5", "w", track_order=False) as f:
        all_scaleoffset(f)
    fcpl = h5py.h5p.create(h5py.h5p.FILE_CREATE)
    set_istore_k(fcpl, 64)
    # h5py's default bounds make HDF5 2.0 store the K in a version 2 superblock; explicit bounds keep version 1
    fapl = h5py.h5p.create(h5py.h5p.FILE_ACCESS)
    fapl.set_libver_bounds(h5py.h5f.LIBVER_EARLIEST, h5py.h5f.LIBVER_LATEST)
    fid = h5py.h5f.create(str(HERE / "h5py_superblock_v1.h5").encode(), h5py.h5f.ACC_TRUNC, fcpl=fcpl, fapl=fapl)
    with h5py.File(fid) as f:
        f.create_dataset("chunked", data=np.arange(100, dtype="f8"), chunks=(10,), compression="gzip")
        f.attrs["superblock"] = np.int32(1)
    with h5py.File(HERE / "h5py_superblock_v2.h5", "w", libver=("v108", "v108")) as f:
        f.create_dataset("chunked", data=np.arange(100, dtype="f8"), chunks=(10,), compression="gzip")
        f.create_group("g").attrs["superblock"] = np.int32(2)
    with h5py.File(HERE / "h5py_userblock.h5", "w", userblock_size=512) as f:
        f.create_dataset("data", data=np.arange(5, dtype="i8"))
    with open(HERE / "h5py_userblock.h5", "r+b") as fh:
        fh.write(b"MNE-CPP user block".ljust(512, b"\x00"))


def h5io_objects():
    """Python objects of every kind h5io writes."""
    return {
        "none": None,
        "true": True,
        "false": False,
        "int": 42,
        "negative": -7,
        "float": 0.1,
        "str": "h\u00e9llo / w\u00f6rld",
        "empty_str": "",
        "datetime": datetime.datetime(2026, 12, 15, 10, 17, 16, 463000),
        "datetime_tz": datetime.datetime(2002, 12, 3, 19, 1, 10, 720100, tzinfo=datetime.timezone.utc),
        "date": datetime.date(2026, 12, 15),
        "timezone": datetime.timezone(datetime.timedelta(hours=1), "CET"),
        "list": [1, "two", 3.0, None, [4, [5]]],
        "tuple": (1.5, "x"),
        "empty_list": [],
        "empty_dict": {},
        "nested": {"a": {"b": {"c": np.arange(3)}}, "with/slash": 1},
        "array_f8": np.arange(6.0).reshape(2, 3) / 3,
        "array_f4": np.array([1.5, -2.25], dtype="f4"),
        "array_i8": np.array([[1, -2], [3, -4]], dtype="i8"),
        "array_u1": np.array([0, 255], dtype="u1"),
        "array_bool": np.array([True, False, True]),
        "array_c16": np.array([1 + 1j, -2.5j]),
        "array_empty": np.zeros((0, 3)),
        "array_scalar": np.array(3.5),
        "array_str": np.array(["ab", "\u00e7d"], dtype=np.dtypes.StringDType()),
        "np_float64": np.float64(2.5),
        "np_int32": np.int32(-3),
        "np_bool": np.bool_(True),
        "csc": scipy.sparse.csc_matrix(np.array([[1.0, 0, 2], [0, 0, 3]])),
        "csr": scipy.sparse.csr_array(np.array([[0, 1.5, 0], [2, 0, 0], [0, 0, -3]])),
    }


def write_h5io_fixtures():
    h5io.write_hdf5(HERE / "h5io_objects.h5", h5io_objects(), overwrite=True, title="h5io", slash="replace")
    h5io.write_hdf5(HERE / "h5io_json.h5", {"payload": {"a": [1, 2.5, "x", None, True]}}, overwrite=True,
                    title="mnepython", use_json=True)


def write_oracle():
    files = sorted(p.name for p in HERE.glob("h5*.h5"))
    oracle = {"generator": "make_hdf5_fixtures.py", "h5py": h5py.__version__, "hdf5": h5py.version.hdf5_version,
              "h5io": h5io.__version__, "files": {name: describe_file(HERE / name) for name in files},
              "h5io_objects": {"h5io_objects.h5": describe_h5io_file(HERE / "h5io_objects.h5", "h5io"),
                               "h5io_json.h5": describe_h5io_file(HERE / "h5io_json.h5", "mnepython")}}
    (HERE / "hdf5_oracle.json").write_text(json.dumps(oracle, indent=1, sort_keys=True) + "\n", encoding="utf-8")


def verify_written():
    files = sorted(p.name for p in HERE.glob("mnecpp_*.h5"))
    if not files:
        sys.exit("no mnecpp_*.h5 here: run test_io_hdf5 with MNE_CPP_HDF5_FIXTURE_DIR set to this directory first")
    oracle = {"generator": "make_hdf5_fixtures.py --verify", "h5py": h5py.__version__,
              "hdf5": h5py.version.hdf5_version, "h5io": h5io.__version__, "files": {}}
    for name in files:
        oracle["files"][name] = describe_file(HERE / name)
    # The h5io objects MNE-CPP wrote read back as the ones h5io wrote (mnecpp_h5io.h5 mirrors h5io_objects())
    if (HERE / "mnecpp_h5io.h5").exists():
        written = h5io.read_hdf5(HERE / "mnecpp_h5io.h5", title="h5io", slash="replace")
        reference = h5io.read_hdf5(HERE / "h5io_objects.h5", title="h5io", slash="replace")
        described, expected = describe_h5io(written), describe_h5io(reference)
        oracle["h5io_objects"] = {"mnecpp_h5io.h5": described}
        # Exact: the oracle encodings (dtypes, shapes, bits) of every member, compared by key
        oracle["h5io_difference"] = " ".join(
            key for key in sorted(set(dict(described["items"])) | set(dict(expected["items"])))
            if dict(described["items"]).get(key) != dict(expected["items"]).get(key))
    (HERE / "mnecpp_written_oracle.json").write_text(json.dumps(oracle, indent=1, sort_keys=True) + "\n",
                                                     encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--verify", action="store_true", help="read the files MNE-CPP wrote with h5py")
    args = parser.parse_args()
    if args.verify:
        verify_written()
        return
    write_h5py_fixtures()
    write_h5io_fixtures()
    write_oracle()


if __name__ == "__main__":
    main()
