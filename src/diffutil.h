#pragma once

// Shared text redaction, native unified diff (LCS), line-count stats, and
// safe in-memory unified patch reconstruction for 3-way diffs and backup previews.

#include <QString>
#include <QStringList>

namespace omakit {

struct DiffStats {
    int added = 0;
    int removed = 0;
};

// Strictly redacts passwords, tokens, API keys, Bearer headers, and PEM private keys
// while preserving non-secret desktop keys like org.freedesktop.impl.portal.Secret=.
QString redactSecrets(const QString &text);

// Splits text on LF/CRLF, trimming a single trailing newline.
QStringList splitLines(const QString &text);

// Fast native unified diff (LCS on trimmed differing window, 3 lines context).
QStringList computeUnifiedDiffLines(const QStringList &a, const QStringList &b, const QString &fromLabel,
                                    const QString &toLabel);

// Counts added (+) and removed (-) content lines in a unified diff string,
// ignoring ---, +++, and @@ headers.
DiffStats countUnifiedDiffLines(const QString &unifiedDiff);

// Reconstructs target text by applying a unified diff to baseText in memory
// (never touches disk). Sets *okOut = true when all hunks match cleanly.
QString applyUnifiedPatchInMemory(const QString &baseText, const QString &unifiedDiff, bool *okOut = nullptr);

} // namespace omakit
