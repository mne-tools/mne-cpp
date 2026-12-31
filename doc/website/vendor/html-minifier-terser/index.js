// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 MNE-CPP Authors
// Christoph Dinh <christoph.dinh@mne-cpp.org>
'use strict';

// Docusaurus and html-webpack-plugin require a CommonJS module with an async minify function.
exports.minify = async (html, options = {}) => {
    const {minify} = await import('html-minifier');
    const {sortClassName, removeScriptTypeAttributes, removeStyleLinkTypeAttributes, ...settings} = options;
    if (sortClassName !== undefined) settings.sortClassNames = sortClassName;
    // Both callers opt in for scripts and styles together. The new API combines these switches.
    if (removeScriptTypeAttributes && removeStyleLinkTypeAttributes) settings.removeDefaultTypeAttributes = true;
    return minify(html, settings);
};
