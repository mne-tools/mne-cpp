#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the BEM fixture and the MNE-Python oracle of the mne_list_bem tests in test_tool_info_helpers.

two_layer-bem.fif holds an ico-2 head (id 4, radius 90 mm) and inner skull (id 1, radius 70 mm), shifted off the
origin, written by mne.write_bem_surfaces. list_bem_oracle.json holds the vertices (m) and the triangles (0-based)
of each surface as mne.read_bem_surfaces reads them back from that file.
"""

import json
import sys
from pathlib import Path

import mne
import numpy as np
from mne._fiff.constants import FIFF

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("error")

OUT = Path(__file__).parent
ico = mne.surface._get_ico_surface(2)
surfs = []
for ident, radius, sigma in ((FIFF.FIFFV_BEM_SURF_ID_HEAD, 0.09, 0.3), (FIFF.FIFFV_BEM_SURF_ID_BRAIN, 0.07, 0.3)):
    rr = ico["rr"] * radius + np.array([0.0012, -0.0034, 0.0405])
    surfs.append(dict(id=ident, sigma=sigma, np=len(rr), ntri=len(ico["tris"]), coord_frame=FIFF.FIFFV_COORD_MRI,
                      rr=rr, tris=ico["tris"].copy()))
mne.write_bem_surfaces(OUT / "two_layer-bem.fif", surfs, overwrite=True)

oracle = {}
for surf in mne.read_bem_surfaces(OUT / "two_layer-bem.fif"):
    oracle[str(surf["id"])] = {"rr": surf["rr"].tolist(), "tris": surf["tris"].tolist()}
(OUT / "list_bem_oracle.json").write_text(json.dumps(oracle) + "\n")
print(mne.__version__)
