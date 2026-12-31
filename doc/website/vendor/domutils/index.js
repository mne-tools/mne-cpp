// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 MNE-CPP Authors
// Christoph Dinh <christoph.dinh@mne-cpp.org>

// css-select and Cheerio still read the node predicates from their domutils adapter.
export * from 'domutils-upstream';
export {hasChildren, isCDATA, isComment, isDocument, isTag, isText} from 'domhandler';

export function findOneChild(test, nodes) {
    return nodes.find(test);
}
