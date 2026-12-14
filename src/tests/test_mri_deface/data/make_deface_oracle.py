#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-BIDS oracle of mne_bids.deface_mri on the T1 of the MNE sample subject.

The landmarks are the MNI fiducials of sample (mne.coreg.get_mni_fiducials) in voxel coordinates of T1.mgz. For the
default offset (-5 mm) and theta (15 degrees) and for offset 10 mm, theta 30 degrees, deface_oracle.json holds what
mne_bids.deface_mri gives: the voxels it blacks out (deface_mri of an image of ones with the affine of T1.mgz) as, per
coronal-axial plane (the second and third voxel axes; the first, left-right, does not matter for a plane tilted about
it), a mask of 256 x 256 in rows of hexadecimal digits, the number of voxels blacked out and the sum of the defaced T1.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_deface_oracle.py
"""

import json
import sys
from pathlib import Path

import nibabel as nib
import numpy as np

import mne
import mne_bids

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SUBJECTS = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data" / "subjects"


def main():
    t1 = nib.load(SUBJECTS / "sample" / "mri" / "T1.mgz")
    fiducials = mne.coreg.get_mni_fiducials("sample", SUBJECTS)
    mri_vox = np.linalg.inv(t1.header.get_vox2ras_tkr())
    landmarks = np.array([mne.transforms.apply_trans(mri_vox, f["r"] * 1000.0) for f in fiducials])
    ones = nib.MGHImage(np.ones(t1.shape, np.float32), t1.affine)
    cases = []
    for offset, theta in ((-5, 15), (10, 30.0)):
        mask = mne_bids.deface_mri(ones, landmarks, offset=offset, theta=theta).get_fdata() == 0
        # The plane is tilted about the left-right axis: every voxel of a row along it is blacked out or none
        assert (mask == mask[:1]).all()
        plane = mask[0]
        defaced = mne_bids.deface_mri(t1, landmarks, offset=offset, theta=theta).get_fdata()
        rows = ["".join(f"{int(''.join('1' if v else '0' for v in row[k:k + 4]), 2):x}" for k in range(0, len(row), 4)) for row in plane]
        cases.append(dict(offset=offset, theta=theta, blacked_out=int(mask.sum()), defaced_sum=float(defaced.sum()), plane=rows))
    oracle = dict(
        mne_version=mne.__version__,
        mne_bids_version=mne_bids.__version__,
        landmarks=landmarks.tolist(),
        shape=[int(n) for n in t1.shape],
        t1_sum=float(np.asarray(t1.dataobj, float).sum()),
        cases=cases,
    )
    with open(HERE / "deface_oracle.json", "w") as out:
        json.dump(oracle, out)
        out.write("\n")
    print([(c["offset"], c["theta"], c["blacked_out"]) for c in cases], landmarks.round(1).tolist())


if __name__ == "__main__":
    main()
