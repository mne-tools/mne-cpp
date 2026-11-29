/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 */

import React from 'react';
import clsx from 'clsx';
import useBaseUrl from '@docusaurus/useBaseUrl';
import CodeBlock from '@theme/CodeBlock';
import { exampleResults } from '@site/src/components/knowledge';
import styles from './styles.module.css';

/** Figures an example wrote with mne::viz::FigureWriter or mne::viz::qt::FigureExporter; one per row on narrow screens, two otherwise. */
export function ExampleFigures({ children }: { children: React.ReactNode }): React.JSX.Element {
    const single = React.Children.count(children) === 1;
    return <div className={clsx(styles.figures, single && styles.single)}>{children}</div>;
}

/** One captioned figure; a click opens it at full resolution. */
export function ExampleFigure({ src, caption }: { src: string; caption: string }): React.JSX.Element {
    const url = useBaseUrl(src);
    return (
        <figure className={styles.figure}>
            <a href={url} target="_blank" rel="noopener noreferrer" className={styles.frame} aria-label={`Open figure: ${caption}`}>
                <img src={url} alt={caption} loading="lazy" />
            </a>
            {caption && <figcaption>{caption}</figcaption>}
        </figure>
    );
}

/**
 * The figures and console output of an example, from its run in this website build
 * (scripts/doxy2mdx/run_examples.py, listed in src/data/example-results.json).
 */
export function ExampleResults({ example }: { example: string }): React.JSX.Element {
    const results = exampleResults(example);
    if (!results.figures.length && !results.output.length) {
        return <p>This example did not run in this build of the website.</p>;
    }
    return (
        <>
            {results.figures.length > 0 && (
                <ExampleFigures>
                    {results.figures.map((figure) => (
                        <ExampleFigure key={figure.src} src={figure.src} caption={figure.caption} />
                    ))}
                </ExampleFigures>
            )}
            {results.output.length > 0 && (
                <CodeBlock language="text" title="Console output">
                    {results.output.join('\n')}
                </CodeBlock>
            )}
        </>
    );
}
