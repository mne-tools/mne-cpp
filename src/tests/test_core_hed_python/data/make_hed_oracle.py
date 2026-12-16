#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the oracle of mne.HEDAnnotations: how hedtools validates and sorts HED strings against HED 8.3.0.

MNE-Python's HEDAnnotations validates each HED string with hedtools (HedString(value, schema).validate with
allow_placeholders=False, warnings ignored), raises "A HED string failed to validate" on any error, keeps the original
string and sorts a copy (tags alphabetically, then groups). hed_oracle.json holds, for a corpus of strings,

- valid: whether hedtools reports no error,
- codes: the codes of the errors, in the order hedtools reports them,
- message: hedtools' printable issue string of the errors (invalid strings only),
- short / long: the sorted string in short and long form (valid strings only),

and, for pairs of strings, whether hedtools' sorted HedStrings are equal (hed.HedString.__eq__), and
what HEDAnnotations does with the strings of MNE-Python's tests (sorting by onset, count, crop, concatenation with
mne.Annotations). The corpus holds the strings of MNE-Python's tests, hand-written strings for each validation rule,
every tag of the schema on its own and extended, and each tag that takes a value with values of its value and unit
classes; and the SHA-256 of the schema hedtools bundles, which MNE-CPP bundles unchanged in resources/hed.

Run from this directory with the pinned reference environment (with hedtools):

    python make_hed_oracle.py
"""

import hashlib
import json
import sys
from importlib.metadata import version
from pathlib import Path

import hed
import mne
from hed.errors import ErrorHandler, ErrorSeverity
from hed.models import HedString

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
VERSION = "8.3.0"
SCHEMA = hed.load_schema_version(VERSION)

MNE_STRINGS = {
    "square": "Sensory-event, Experimental-stimulus, Visual-presentation, (Square, "
    "DarkBlue,   (Center-of, Computer-screen))",
    "tone": "Sensory-event, Experimental-stimulus, Auditory-presentation, (Tone, Frequency/550 Hz)",
    "press": "Agent-action, (Experiment-participant, (Press, Mouse-button))",
    "word": "Sensory-event, (Word, Label/Word-look), Auditory-presentation, Visual-presentation",
}

HANDWRITTEN = [
    # Well-formed strings, tag forms and grouping
    "foo", "", "  ", "n/a", "Red", "red", "RED", "Event/Sensory-event",
    "Property/Sensory-property/Sensory-attribute/Visual-attribute/Color/CSS-color/Red-color/Red", "Sensory-event,Red",
    "(Red, Blue), Green", "((Red))", "(Red, (Blue, (Green)))", "Red, (Blue, Green), (Green, Blue)",
    # Extensions
    "Item/Blech", "Item/Blech/Blah", "Item/Blech/3", "Object/Square", "Red/Blue", "Size/3", "Item/Object/Red",
    "Event/Red", "Agent-action/Press", "Mouse-button/Left", "Mouse-button/3", "Computer-mouse/Optical", "Press/Hard",
    "Press/Down/Hard", "Square/Big", "Square/Blue", "Rectangle/Square", "Black/Dark", "Sensory-presentation/Haptic",
    "Agent-action/Grab", "Agent/Robot", "Animal-agent/Dog", "Recording/x", "Item/Blech/Item",
    # Values and units
    "Frequency/550 Hz", "Frequency/550", "Frequency/550 kHz", "Frequency/550 khz", "Frequency/550 KHz",
    "Frequency/550 hertz", "Frequency/550 kilohertz", "Frequency/550Hz", "Frequency/x Hz", "Frequency/-3e2 Hz",
    "Frequency/3e Hz", "Frequency/ 3 Hz", "Frequency/3  Hz", "Frequency/3 Hz s", "Frequency/#", "Frequency/# Hz",
    "Age/12", "Age/twelve", "Distance/3 cm", "Distance/3 cmm", "Distance/3 meters", "Distance/3 metres",
    "Distance/3 feet", "Distance/3 foot", "Distance/3 inches", "Distance/3 km", "Distance/3 kilometers",
    "Distance/3 Meter", "Speed/3 km-per-h", "Speed/3 m-per-s", "Speed/3 mph", "Speed/3 cm-per-ms",
    "Speed/3 kmm-per-s", "Rate-of-change/3 m-per-s^2", "Acceleration/3 m-per-s^2", "Acceleration/3 cm-per-s^2",
    "Area/3 m^2", "Area/3 mm^2", "Volume/3 m^3", "Volume/3 cm^3", "Jerk-rate/3 m-per-s^3",
    "Temperature/30 oC", "Temperature/30 degree Celsius", "Temperature/30 degree-Celsius",
    "Temperature/30 degrees-Celsius", "Time-value/3 s", "Time-value/3", "Time-value/3 Hz", "Frequency/3 s",
    "Angle/3 rad", "Angle/3 radians", "Angle/3 degrees", "Angle/3 deg", "Angle/3 mrad", "Weight/3 g", "Weight/3 kg",
    "Weight/3 lbs", "Weight/3 lb", "Weight/3 pounds", "Weight/3 grams", "Memory-size/3 B", "Memory-size/3 kB",
    "Memory-size/3 KB", "Memory-size/3 bytes", "Memory-size/3 megabytes", "Sound-volume/3 dB", "Sound-volume/3 cd",
    "Luminance/3 cd", "Luminance/3 candela", "Magnetic-field/3 T", "Magnetic-field/3 tesla", "Magnetic-field/3 mT",
    "Electric-potential/3 uV", "Electric-potential/3 V", "Electric-potential/3 mV", "Electric-potential/3 volts",
    "Electric-potential/3 microvolts", "Electric-potential/3 kuV", "Currency-value/3 $", "Currency-value/$3",
    "Currency-value/$ 3", "Currency-value/3 dollars", "Currency-value/3 euros", "Currency-value/3 points",
    "Date-time/2026-09-30T09:55:00", "Date-time/2026-02-31T09:55:00", "Date-time/2026-09-30", "Date-time/Today",
    "Parameter-value/3.5e-2", "Parameter-value/abc", "Parameter-value/a b c", "Parameter-value/a(b)",
    "Parameter-value/a#b", "Parameter-label/abc", "Parameter-label/a b", "ID/abc", "ID/a b", "ID/3",
    "Description/Some free text, here", "Description/Some free text here", "Description/with: colon",
    "Description/with (paren)", "Description/50%", "Description/a/b", "Item-count/3", "Item-count/3.5",
    "Item-count/three", "Probability/0.5", "Data-maximum/3 uV", "Data-maximum/3", "Data-value/3 uV",
    "Label/#", "Label/a b", "Label/x.y", "Label/x/y", "Label/x_y", "Label/x-y", "Label/Ünïcode", "Label/3",
    "Label/a,b", "Frequency/550 Hz, Frequency/440 Hz", "(Frequency/550 Hz), (Frequency/440 Hz)",
    # Reserved tags: temporal, definitions, context
    "Duration/2 s", "(Duration/2 s, (Red))", "(Duration/2 s, Red)", "(Duration/2 s, (Red), (Blue))",
    "(Duration/2 ms, (Red))", "(Duration/2 seconds, (Red))", "(Duration/2 min, (Red))", "(Duration/2 minutes, (Red))",
    "(Duration/2 hours, (Red))", "(Duration/2 days, (Red))", "(Duration/2 s, Sensory-event)", "(Delay/2 s, (Red))",
    "(Delay/2 s, Red)", "Delay/2 s", "(Delay/2 s, Duration/1 s, (Red))", "(Duration/1 s, Duration/2 s, (Red))",
    "Duration", "Delay", "Onset", "(Onset)", "(Onset, (Red))", "Offset", "(Offset)", "Inset", "(Inset, (Red))",
    "Event-context", "(Event-context)", "(Event-context, Red)", "(Event-context, (Red))",
    "(Red, (Event-context, (Blue)))", "((Duration/2 s, (Red)))", "Def/Foo", "(Def/Foo)", "Def-expand/Foo",
    "(Def-expand/Foo, (Red))", "Definition/Foo", "(Definition/Foo, (Red))", "(Definition/Foo)", "Def", "Definition",
    "Def/Foo/3", "Duration/2 s/3", "Onset/Now", "Def-expand", "Event-context/A", "Definition/Foo/#",
    "(Definition/Foo/#, (Red))", "(Def/Foo, (Red))", "(Onset, Def/Foo)", "(Onset, Offset, (Red))",
    # Repetition
    "Red, Red", "Red, red", "(Red, Blue), (Blue, Red)", "(Red, Blue), (Red, Blue)", "((Red, Blue)), ((Blue, Red))",
    "Sensory-event, Sensory-event", "Sensory-event, (Sensory-event)", "Visual-presentation, (Visual-presentation)",
    "Agent-action, Agent-action", "Red, Event/Red", "(Red, (Blue)), (Red, (Blue))",
    # Delimiters, parentheses, characters
    "Red,, Blue", ",Red", "Red,", "Red, ()", "()", "(Red,)", "(, Red)", "(Red", "Red)", ")Red(", "Red (Blue)",
    "(Red) Blue", "(Red)(Blue)", "Red Blue", "Red~", "Red[1]", "Red{1}", "{Red}", "Red\"", "Red\tBlue", "sc:Red",
    "1a:Red", "Red:Blue", "Item//Red", "/Red", "Red/", "Red/ ", " Red", "Red ", "Item/ /Red", "Item/Bl ech",
    "Item/Bl.ech", "Item/Blé", "Item/Bl#ech",
    # Larger strings
    "Experiment-participant, (Press, Mouse-button)",
    "Item/Object/Man-made-object/Device/IO-device/Input-device/Computer-mouse/Mouse-button",
    "Property/Informational-property/Label/Word-look", "Informational-property/Label/X", "Task-event-role",
    "Experimental-stimulus, Participant-response", "(Tone, Frequency/550 Hz)",
    "Sensory-event, Experimental-stimulus, (Tone, Frequency/550 Hz), Auditory-presentation",
    # Edge cases of the tag finder and the group rules
    "N/A", " n/a ", "Frequency/", "Red/", "Label/", "Def-expand/Foo", "(Def-expand/Foo)", "(Onset)", "(Offset, (Red))",
    "(Event-context, Red), (Event-context, Blue)", "(Duration/1 s, Delay/2 s, (Red))", "(Onset, Delay/2 s)",
    "(Onset, Onset)", "(Duration/1 s, Onset, (Red))", "((Onset))", "(Red, (Duration/2 s, (Blue)))",
    "Date-time/2028-02-29T10:00:00", "Date-time/2027-02-29T10:00:00", "Date-time/2026-09-30T09:55:00.1234567",
    "Date-time/2026-09-30T09:55:00+02:00", "Date-time/2026-09-30T24:00:00", "Date-time/0000-01-01T00:00:00",
    "Item/Straße", "Label/Straße", "Item/ẞig", "Label/日本", "Item/日本", "Parameter-value/a~b", "Red\nBlue",
    "Frequency/.5 Hz", "Frequency/5. Hz", "Frequency/+5e+3 kHz", "Frequency/5 MHz", "Frequency/5 megahertz",
    "Speed/3 m-per-ms", "Speed/3 mm-per-s", "Acceleration/3 km-per-ms^2", "Area/3 km^2", "Item/a:b",
]

PAIRS = [
    ("Red, Blue", "Blue, Red"), ("Red, Blue", "blue, red"), ("(Red, Blue), Green", "Green, (Blue, Red)"),
    ("Red", "Event/Red"),
    ("Red", "Property/Sensory-property/Sensory-attribute/Visual-attribute/Color/CSS-color/Red-color/Red"),
    ("Red", "Blue"), ("(Red)", "Red"), ("Label/Abc", "Label/abc"), ("Item/Blech", "Item/blech"),
    ("Frequency/550 Hz", "Frequency/550  Hz"), (MNE_STRINGS["tone"], MNE_STRINGS["tone"].replace(" ", "")),
    (MNE_STRINGS["tone"], "Auditory-presentation,Experimental-stimulus,Sensory-event,(Frequency/550 Hz,Tone)"),
    (MNE_STRINGS["square"], MNE_STRINGS["word"]), ("(Red, (Blue, Green))", "((Green, Blue), Red)"),
    ("(Red, (Blue, Green))", "((Green, Blue), Blue)"), ("", "  "), ("Red, (Blue)", "(Blue), Red"),
]


def schema_corpus():
    """Return every tag on its own and extended, and tags that take a value with values of their classes."""
    strings = []
    unit_classes = SCHEMA.unit_classes
    for name, entry in SCHEMA.tags.items():
        if name.endswith("/#"):
            parent = entry.long_tag_name.rsplit("/", 1)[-1]
            strings += [f"{parent}/3", f"{parent}/abc", f"{parent}/-1.5e3", f"{parent}/a-b_c"]
            for class_name in entry.unit_classes:
                for unit_name, unit in unit_classes[class_name].units.items():
                    strings.append(f"{parent}/2 {unit_name}")
                    if not unit.has_attribute("unitSymbol"):
                        strings.append(f"{parent}/2 {unit_name}s")
                    for modifier in unit.unit_modifiers[:2]:
                        strings.append(f"{parent}/2 {modifier.name}{unit_name}")
            continue
        strings += [entry.short_tag_name, entry.long_tag_name, f"{entry.short_tag_name}/Extension"]
    return strings


def check(string):
    """Return hedtools' verdict on one string, as MNE-Python's HEDAnnotations asks for it."""
    hs = HedString(string, SCHEMA)
    issues = hs.validate(allow_placeholders=False, error_handler=ErrorHandler(check_for_warnings=False))
    errors = [issue for issue in issues if issue.get("severity", ErrorSeverity.ERROR) == ErrorSeverity.ERROR]
    record = {"string": string, "valid": not errors, "codes": [issue["code"] for issue in errors]}
    if errors:
        record["message"] = hed.get_printable_issue_string(errors)
    if not errors:
        hs.sort()
        record["short"] = hs.get_as_short()
        record["long"] = hs.get_as_long()
    return record


def sorted_hed(string):
    hs = HedString(string, SCHEMA)
    hs.sort()
    return hs


def main():
    corpus = list(MNE_STRINGS.values()) + HANDWRITTEN + schema_corpus()
    seen = set()
    records = []
    for string in corpus:
        if string in seen:
            continue
        seen.add(string)
        records.append(check(string))
    pairs = [{"a": a, "b": b, "equal": bool(sorted_hed(a) == sorted_hed(b))} for a, b in PAIRS]

    # What HEDAnnotations does beyond validation, with the strings of MNE-Python's tests
    values = MNE_STRINGS
    ann = mne.HEDAnnotations(onset=[3, 2, 1], duration=[0.1, 0.0, 0.3], description=["d", "c", "a"],
                             hed_string=[values["square"], values["tone"], values["press"]])
    ann_crop = mne.HEDAnnotations(onset=[1, 3, 5, 7], duration=[0.5] * 4, description=["a", "b", "c", "d"],
                                  hed_string=[values["press"], values["tone"], values["square"], values["word"]])
    cropped = ann_crop.copy().crop(tmin=2, tmax=6)
    cropped2 = ann_crop.copy().crop(tmin=0.5, tmax=1.25)
    reg = mne.Annotations(onset=[2, 3], duration=[0.3, 0.4], description=["plain1", "plain2"],
                          extras=[{"run": 3}, {}])
    hed_ann = mne.HEDAnnotations(onset=[0, 1], duration=[0.1, 0.2], description=["tone", "press"],
                                 hed_string=[values["tone"], values["press"]], extras=[{"run": 1}, {"run": 2}])
    combined = hed_ann + reg
    try:
        mne.HEDAnnotations(onset=[1], duration=[0.1], description=["a"], hed_string=["foo"])
        message = ""
    except ValueError as err:
        message = str(err)
    appended = ann.copy()
    appended.append(onset=1.5, duration=0.2, description="b", hed_string=values["word"])
    deleted = appended.copy()
    deleted.delete([0, 2])
    try:
        mne.HEDAnnotations(onset=[1], duration=[0.1], description=["a"], hed_string=[values["tone"]],
                           extras=[{"hed_string": "bad"}])
        reserved = ""
    except ValueError as err:
        reserved = str(err)
    many = mne.HEDAnnotations(onset=list(range(7)), duration=[0.0] * 7, description=["x"] * 7,
                              hed_string=["Red", "Blue", "Green", "Red, Blue", "Square", "Tone", "Press"],
                              ch_names=[["EEG 001"]] + [[]] * 6)
    reversed_combined = reg + hed_ann

    oracle = {
        "generator": "make_hed_oracle.py",
        "mne_version": mne.__version__,
        "hedtools_version": version("hedtools"),
        "hed_version": VERSION,
        "schema_sha256": hashlib.sha256((Path(hed.__file__).parent / "schema" / "schema_data" / f"HED{VERSION}.xml").read_bytes()).hexdigest(),
        "strings": records,
        "pairs": pairs,
        "annotations": {
            "onset": [float(x) for x in ann.onset],
            "hed_string": list(ann.hed_string),
            "count": ann.count(),
            "repr": repr(ann),
            "crop": {"onset": [float(x) for x in cropped.onset], "description": list(cropped.description),
                     "hed_string": list(cropped.hed_string)},
            "crop_clip": {"onset": [float(x) for x in cropped2.onset],
                          "duration": [float(x) for x in cropped2.duration],
                          "hed_string": list(cropped2.hed_string)},
            "concatenated": {"type": type(combined).__name__, "onset": [float(x) for x in combined.onset],
                             "description": list(combined.description),
                             "extras": [dict(e) for e in combined.extras]},
            "invalid_message": message,
            "appended": {"onset": [float(x) for x in appended.onset], "hed_string": list(appended.hed_string)},
            "deleted": {"onset": [float(x) for x in deleted.onset], "hed_string": list(deleted.hed_string)},
            "reserved_message": reserved,
            "many_repr": repr(many),
            "reversed_concatenated": {"onset": [float(x) for x in reversed_combined.onset],
                                      "description": list(reversed_combined.description),
                                      "extras": [dict(e) for e in reversed_combined.extras]},
        },
    }
    (HERE / "hed_oracle.json").write_text(json.dumps(oracle, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    n_valid = sum(r["valid"] for r in records)
    print(f"{len(records)} strings ({n_valid} valid), {len(pairs)} pairs")


if __name__ == "__main__":
    main()
