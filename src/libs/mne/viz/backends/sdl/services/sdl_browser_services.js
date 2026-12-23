/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_browser_services.js
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The page's side of the browser host services of mne_viz_sdl (sdl_browser_services.cpp): an Emscripten
 *           JavaScript library, linked into every program with mne_viz_sdl in WebAssembly (--js-library).
 */

addToLibrary({
    // The paste events of the page fill the clipboard the application reads
    mne_viz_sdl_js_start: () => {
        if (Module.mneBrowserServices) {
            return;
        }
        Module.mneBrowserServices = true;
        Module.mneClipboard = Module.mneClipboard || "";
        document.addEventListener("paste", (event) => {
            const text = event.clipboardData ? event.clipboardData.getData("text/plain") : "";
            if (text) {
                Module.mneClipboard = text;
            }
        });
    },

    // The stack pointer of now, back in place once the unwinding is over (a microtask runs before any other task)
    mne_viz_sdl_js_keep_stack__deps: ["$stackSave", "$stackRestore"],
    mne_viz_sdl_js_keep_stack: () => {
        const kept = stackSave();
        queueMicrotask(() => stackRestore(kept));
    },

    // A file picker; the chosen files are copied into /home/web_user/files (a folder with its relative paths)
    mne_viz_sdl_js_pick__deps: ["$FS", "$UTF8ToString", "$stringToNewUTF8", "mne_viz_sdl_browser_chosen"],
    mne_viz_sdl_js_pick: (id, folder, many, acceptText) => {
        const accept = UTF8ToString(acceptText);
        const input = document.createElement("input");
        input.type = "file";
        input.style.display = "none";
        if (folder) {
            input.webkitdirectory = true;
            input.multiple = true;
        } else {
            input.multiple = !!many;
            if (accept) {
                input.accept = accept;
            }
        }
        let settled = false;
        const finish = (paths) => {
            if (settled) {
                return;
            }
            settled = true;
            input.remove();
            if (Module.onFilesLoaded) {
                Module.onFilesLoaded(paths);
            }
            _mne_viz_sdl_browser_chosen(id, stringToNewUTF8(paths.join("\n")));
        };
        input.addEventListener("cancel", () => finish([]));
        input.addEventListener("change", async () => {
            const files = Array.from(input.files || []);
            // Two picked datasets can have the same folder name and different files or sidecars.
            const root = folder ? "/home/web_user/files/folder-" + id : "/home/web_user/files";
            const paths = [];
            try {
                for (let i = 0; i < files.length; ++i) {
                    const file = files[i];
                    const relative = folder && file.webkitRelativePath ? file.webkitRelativePath : file.name;
                    const path = root + "/" + relative;
                    if (Module.onFilesLoading) {
                        Module.onFilesLoading(i, files.length, relative);
                    }
                    FS.mkdirTree(path.substring(0, path.lastIndexOf("/")));
                    FS.writeFile(path, new Uint8Array(await file.arrayBuffer()));
                    if (!folder) {
                        paths.push(path);
                    }
                }
                if (folder && files.length > 0) {
                    paths.push(root + "/" + files[0].webkitRelativePath.split("/")[0]);
                }
            } catch (error) {
                console.error("MNE-CPP: the chosen files could not be read: " + error);
                paths.length = 0;
            }
            finish(paths);
        });
        document.body.appendChild(input);
        input.click();
    },

    // Where to save: the File System Access API where the browser has it, else the name of the download
    mne_viz_sdl_js_save__deps: ["$FS", "$UTF8ToString", "$stringToNewUTF8", "mne_viz_sdl_browser_chosen"],
    mne_viz_sdl_js_save: (id, suggestedText, acceptText) => {
        const suggested = UTF8ToString(suggestedText);
        const accept = UTF8ToString(acceptText);
        const folder = "/home/web_user/Downloads";
        const pathOf = (name) => folder + "/" + name.split("/").join("_");
        const chosen = (name) => {
            if (name) {
                FS.mkdirTree(folder);
            }
            _mne_viz_sdl_browser_chosen(id, stringToNewUTF8(name ? pathOf(name) : ""));
        };
        if (window.showSaveFilePicker) {
            const options = {suggestedName: suggested};
            if (accept) {
                options.types = [{description: suggested, accept: {"application/octet-stream": accept.split(",")}}];
            }
            window.showSaveFilePicker(options).then((handle) => {
                Module.mneSaveHandles = Module.mneSaveHandles || {};
                Module.mneSaveHandles[pathOf(handle.name)] = handle;
                chosen(handle.name);
            }, () => chosen(""));
            return;
        }
        chosen(window.prompt("Save as", suggested) || "");
    },

    // A written file goes to the handle the person chose, else it is downloaded
    mne_viz_sdl_js_deliver__deps: ["$FS", "$UTF8ToString"],
    mne_viz_sdl_js_deliver: (pathText) => {
        const path = UTF8ToString(pathText);
        const bytes = FS.readFile(path);
        const handles = Module.mneSaveHandles || {};
        const handle = handles[path];
        if (handle) {
            Reflect.deleteProperty(handles, path);
            handle.createWritable().then(async (stream) => {
                await stream.write(bytes);
                await stream.close();
            }).catch((error) => console.error("MNE-CPP: " + path + " could not be saved: " + error));
            return;
        }
        const url = URL.createObjectURL(new Blob([bytes], {type: "application/octet-stream"}));
        const link = document.createElement("a");
        link.href = url;
        link.download = path.substring(path.lastIndexOf("/") + 1);
        document.body.appendChild(link);
        link.click();
        link.remove();
        setTimeout(() => URL.revokeObjectURL(url), 60000);
    },

    mne_viz_sdl_js_first_frame: () => {
        if (Module.onFirstFrame) {
            Module.onFirstFrame();
        }
    },

    mne_viz_sdl_js_ended: () => {
        if (Module.onApplicationEnded) {
            Module.onApplicationEnded();
        }
    },

    mne_viz_sdl_js_set_clipboard__deps: ["$UTF8ToString"],
    mne_viz_sdl_js_set_clipboard: (textUtf8) => {
        const text = UTF8ToString(textUtf8);
        Module.mneClipboard = text;
        if (navigator.clipboard && navigator.clipboard.writeText) {
            navigator.clipboard.writeText(text).catch(() => {});
        }
    },

    mne_viz_sdl_js_clipboard__deps: ["$stringToNewUTF8"],
    mne_viz_sdl_js_clipboard: () => stringToNewUTF8(Module.mneClipboard || ""),
});
