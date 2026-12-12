// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>
//
// Start menu, Applications folder and desktop menu entries for the GUI applications; on Windows the files MNE reads
// open in MNE Inspect, the quick viewer, on a double click (macOS: the document types of its bundle).

var applications = [
    { binary: "mne_scan", name: "MNE Scan", comment: "Real-time MEG/EEG acquisition and processing" },
    { binary: "mne_analyze", name: "MNE Analyze", comment: "Source analysis of MEG/EEG and an inspector of every MNE file" },
    { binary: "mne_inspect", name: "MNE Inspect", comment: "Quick viewer of every MNE file: raw data, evoked responses, estimates, MRI" },
    { binary: "mne_browse", name: "MNE Browse", comment: "Browse raw MEG/EEG recordings" },
    { binary: "mne_anonymize_gui", name: "MNE Anonymize", comment: "Remove personal information from FIFF files" },
    { binary: "mne_digitize", name: "MNE Digitize", comment: "Digitize a head with a Polhemus Fastrak before a measurement" }
];

// The files a double click opens in MNE Inspect: extension, description, MIME type
var inspectedTypes = [
    ["fif", "MEG and EEG data (FIFF)", "application/x-fiff"],
    ["stc", "MNE source estimate", "application/x-mne-stc"],
    ["mgz", "FreeSurfer MRI volume", "application/x-freesurfer-mgz"],
    ["mgh", "FreeSurfer MRI volume", "application/x-freesurfer-mgh"],
    ["dip", "MNE dipoles", "application/x-mne-dip"],
    ["bdip", "MNE dipoles (xfit)", "application/x-mne-bdip"],
    ["mna", "MNA project", "application/x-mne-mna"]
];

function Component()
{
}

Component.prototype.createOperations = function()
{
    component.createOperations();
    var target = installer.value("TargetDir");

    if (systemInfo.kernelType === "darwin") {
        // /Applications when the user may write there, ~/Applications otherwise; links only, the bundles stay in bin
        var links = "", unlinks = "";
        for (var i = 0; i < applications.length; ++i) {
            var app = applications[i];
            links += "ln -sfn \"" + target + "/bin/" + app.binary + ".app\" \"$d/" + app.name + ".app\"; ";
            unlinks += "rm -f \"/Applications/MNE-CPP/" + app.name + ".app\" \"$HOME/Applications/MNE-CPP/" + app.name + ".app\"; ";
        }
        component.addOperation("Execute", "/bin/sh", "-c",
            "d=/Applications; [ -w \"$d\" ] || d=\"$HOME/Applications\"; d=\"$d/MNE-CPP\"; mkdir -p \"$d\" && " + links,
            "UNDOEXECUTE", "/bin/sh", "-c",
            unlinks + "rmdir /Applications/MNE-CPP \"$HOME/Applications/MNE-CPP\" 2>/dev/null; true");
        return;
    }

    for (var j = 0; j < applications.length; ++j) {
        var entry = applications[j];
        if (systemInfo.kernelType === "winnt") {
            var exe = installer.toNativeSeparators(target + "/bin/" + entry.binary + ".exe");
            component.addOperation("CreateShortcut", exe, "@StartMenuDir@/" + entry.name + ".lnk",
                "workingDirectory=" + installer.toNativeSeparators(target + "/bin"),
                "description=" + entry.comment);
            if (entry.binary === "mne_inspect") {
                for (var k = 0; k < inspectedTypes.length; ++k) {
                    var type = inspectedTypes[k];
                    component.addOperation("RegisterFileType", type[0], "\"" + exe + "\" \"%1\"", type[1], type[2], exe + ",0",
                        "ProgId=MNECPP.Inspect." + type[0]);
                }
            }
        } else {
            component.addOperation("CreateDesktopEntry", "mne-cpp-" + entry.binary + ".desktop",
                "Type=Application\nName=" + entry.name + "\nComment=" + entry.comment +
                "\nExec=\"" + target + "/bin/" + entry.binary + "\" %F\nIcon=" + target + "/resources/icons/" +
                entry.binary + ".png\nTerminal=false\nCategories=Science;MedicalSoftware;Education;" +
                (entry.binary === "mne_inspect" ? "\nMimeType=" + inspectedTypes.map(function(t) { return t[2]; }).join(";") + ";" : ""));
        }
    }
}
