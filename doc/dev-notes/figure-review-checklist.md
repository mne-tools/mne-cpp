# Figure review checklist

When a pull request changes the figures of the examples gallery, the `FigureReview` job of the Pull Request
pipeline (`.github/workflows/_reusable-browser-docs.yml`, T19.7) compares them with the figures of the base
branch (`scripts/doxy2mdx/figure_review.py`) and uploads the `figure-review` artifact: `index.html` with every
changed figure as before | after | difference (changed pixels in red), the new and removed figures, and the diffs
of the placement records (`NN_<name>.placement.json`, T19.4). The job summary lists the same and links the
artifact. A figure counts as changed when more than 0.001 % of its pixels (ten pixels of a megapixel figure) differ by more
than 16 of 255 in a channel.

The job fails until the box *"I reviewed the changed gallery figures with the figure review checklist"* of the pull
request template is ticked in the description. Tick it only after going through the list below for every changed,
new and removed figure, then re-run the `FigureReview` job (it reads the description as it is now).

Scientific correctness comes first (D45): a figure that builds and looks plausible is not yet correct.

## For every changed or new figure

- [ ] **Expected anatomy.** The data lands where the physiology puts it: auditory responses on the superior
      temporal gyrus (transverse temporal / superior temporal labels) of both hemispheres, visual responses on the
      calcarine cortex (pericalcarine, cuneus, lingual, lateral occipital), somatosensory responses on the
      postcentral gyrus; sensors over the helmet region of the scalp, EEG electrodes on the scalp, dipoles in the
      cortex. The expectations of `src/examples/<example>/expected_anatomy.json` still hold, and a new spatial
      figure has its expectation there (or a reason why it has none).
- [ ] **Frames.** Every position is drawn in one coordinate frame (device, head or MRI) and the transforms
      between them are the subject's (`-trans.fif`); nothing is off the mesh, no cluster is empty, no transform is
      missing (no `[placement/...]` warning in `output.txt` that the example does not expect).
- [ ] **View conventions.** Left is left: from the left the left hemisphere shows its lateral side with anterior
      on the left of the image, from the right anterior is on the right, superior is up; from above and below
      anterior is up, the left hemisphere is on the left from above and from behind. Nothing is mirrored or
      upside down.
- [ ] **Colour scales.** The colour map, its limits (signed data symmetric about zero), thresholds and units match
      the data and the caption, and are the same across figures meant to be compared; the colour bar is labelled.
- [ ] **Compared with MNE-Python.** Where MNE-Python has the counterpart, the values, the peak (vertex, aparc
      label, MRI position, time) and the picture agree with it (`scripts/parity/check_example_placement.py`, the
      parity tests); a difference is explained in the pull request.
- [ ] **Placement records.** Every change in a placement record diff (peak label, position, vertex, frame) follows
      from the change of the pull request and is explained in its description.
- [ ] **Axes, labels and caption.** Axes have units and the right ranges (time in s or ms, frequencies in Hz,
      amplitudes in fT, fT/cm, uV or the unit of the estimate); channel names, labels and the caption say what
      the figure shows.

## For the run as a whole

- [ ] Changes outside the purpose of the pull request are explained or fixed, not accepted silently.
- [ ] Removed figures are intended, and the example still writes the figures its page needs.

## Releases

The release notes link the reviewed figures: `CreateRelease` in `.github/workflows/main.yml` appends the section
written by `figure_review.py release-notes`, which links the `figure-review` artifact of the release pull request
(staging into main) that the tagged commit contains. The review of the release pull request compares the figures
with those of main's last run (kept 90 days). If the section reports that no review was found (the pull request was
merged without one, or its artifact expired), re-run the `FigureReview` job of the release pull request before the
tag and add the link to the release notes by hand.
