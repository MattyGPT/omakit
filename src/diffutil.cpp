#include "diffutil.h"

#include <QRegularExpression>

#include <algorithm>
#include <vector>

namespace omakit {

QString redactSecrets(const QString &text) {
    if (text.isEmpty())
        return text;

    static const QRegularExpression secretLineRe(
        QStringLiteral(
            R"(^([+-]?\s*(?:export\s+)?["']?[A-Za-z0-9_.-]*(?:PASSWORD|PASSWD|SECRET|TOKEN|API_KEY|APIKEY|PRIVATE_KEY|ACCESS_KEY|AUTH_KEY|CLIENT_SECRET)[A-Za-z0-9_.-]*["']?\s*[:=]\s*)(.+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression bearerRe(
        QStringLiteral(R"((Bearer\s+)[A-Za-z0-9._~+/=-]{8,})"),
        QRegularExpression::CaseInsensitiveOption);

    const QStringList inputLines = text.split(QLatin1Char('\n'));
    QStringList outLines;
    outLines.reserve(inputLines.size());

    bool inPrivateKey = false;
    for (QString line : inputLines) {
        if (line.contains(QLatin1String("BEGIN")) && line.contains(QLatin1String("PRIVATE KEY"))) {
            inPrivateKey = true;
            outLines.append(QStringLiteral("[REDACTED PRIVATE KEY BLOCK]"));
            continue;
        }
        if (inPrivateKey) {
            if (line.contains(QLatin1String("END")) && line.contains(QLatin1String("PRIVATE KEY")))
                inPrivateKey = false;
            continue;
        }

        if (!line.contains(QLatin1String("org.freedesktop.impl.portal.Secret="))) {
            const QRegularExpressionMatch m = secretLineRe.match(line);
            if (m.hasMatch()) {
                const QString prefix = m.captured(1);
                const QString rawVal = m.captured(2).trimmed();
                if (rawVal.startsWith(QLatin1Char('"')) && rawVal.endsWith(QLatin1String("\","))) {
                    line = prefix + QStringLiteral("\"[REDACTED]\",");
                } else if (rawVal.startsWith(QLatin1Char('"')) && rawVal.endsWith(QLatin1Char('"'))) {
                    line = prefix + QStringLiteral("\"[REDACTED]\"");
                } else if (rawVal.startsWith(QLatin1Char('\'')) && rawVal.endsWith(QLatin1Char('\''))) {
                    line = prefix + QStringLiteral("'[REDACTED]'");
                } else {
                    line = prefix + QStringLiteral("[REDACTED]");
                }
            }
        }

        line.replace(bearerRe, QStringLiteral("\\1[REDACTED]"));
        outLines.append(line);
    }

    return outLines.join(QLatin1Char('\n'));
}

QStringList splitLines(const QString &text) {
    if (text.isEmpty())
        return {};
    QString normalized = text;
    normalized.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    if (normalized.endsWith(QLatin1Char('\n')))
        normalized.chop(1);
    return normalized.split(QLatin1Char('\n'));
}

QStringList computeUnifiedDiffLines(const QStringList &a, const QStringList &b, const QString &fromLabel,
                                    const QString &toLabel) {
    const int nA = static_cast<int>(a.size());
    const int nB = static_cast<int>(b.size());

    int prefix = 0;
    while (prefix < nA && prefix < nB && a.at(prefix) == b.at(prefix))
        ++prefix;

    int suffix = 0;
    while (suffix < (nA - prefix) && suffix < (nB - prefix)
           && a.at(nA - 1 - suffix) == b.at(nB - 1 - suffix)) {
        ++suffix;
    }

    const int midA = nA - prefix - suffix;
    const int midB = nB - prefix - suffix;
    if (midA == 0 && midB == 0)
        return {};

    struct EditOp {
        char kind; // ' ', '-', '+'
        QString line;
    };

    std::vector<EditOp> ops;
    ops.reserve(static_cast<size_t>(nA + nB));
    for (int i = 0; i < prefix; ++i)
        ops.push_back({' ', a.at(i)});

    const qint64 tableSize = static_cast<qint64>(midA + 1) * static_cast<qint64>(midB + 1);
    if (tableSize <= 2000000) {
        const int cols = midB + 1;
        std::vector<int> dp(static_cast<size_t>(tableSize), 0);
        for (int i = midA - 1; i >= 0; --i) {
            const int row = i * cols;
            const int nextRow = (i + 1) * cols;
            for (int j = midB - 1; j >= 0; --j) {
                if (a.at(prefix + i) == b.at(prefix + j))
                    dp[static_cast<size_t>(row + j)] = dp[static_cast<size_t>(nextRow + j + 1)] + 1;
                else
                    dp[static_cast<size_t>(row + j)] =
                        std::max(dp[static_cast<size_t>(nextRow + j)], dp[static_cast<size_t>(row + j + 1)]);
            }
        }
        int i = 0;
        int j = 0;
        while (i < midA || j < midB) {
            if (i < midA && j < midB && a.at(prefix + i) == b.at(prefix + j)) {
                ops.push_back({' ', a.at(prefix + i)});
                ++i;
                ++j;
            } else if (i < midA
                       && (j == midB
                           || dp[static_cast<size_t>((i + 1) * cols + j)]
                                  >= dp[static_cast<size_t>(i * cols + j + 1)])) {
                ops.push_back({'-', a.at(prefix + i)});
                ++i;
            } else {
                ops.push_back({'+', b.at(prefix + j)});
                ++j;
            }
        }
    } else {
        for (int i = 0; i < midA; ++i)
            ops.push_back({'-', a.at(prefix + i)});
        for (int j = 0; j < midB; ++j)
            ops.push_back({'+', b.at(prefix + j)});
    }

    for (int i = nA - suffix; i < nA; ++i)
        ops.push_back({' ', a.at(i)});

    constexpr int ctx = 3;
    const int totalOps = static_cast<int>(ops.size());
    std::vector<bool> keep(static_cast<size_t>(totalOps), false);
    for (int i = 0; i < totalOps; ++i) {
        if (ops[static_cast<size_t>(i)].kind != ' ') {
            const int lo = std::max(0, i - ctx);
            const int hi = std::min(totalOps - 1, i + ctx);
            for (int k = lo; k <= hi; ++k)
                keep[static_cast<size_t>(k)] = true;
        }
    }

    std::vector<int> oldLine(static_cast<size_t>(totalOps), 1);
    std::vector<int> newLine(static_cast<size_t>(totalOps), 1);
    int curOld = 1;
    int curNew = 1;
    for (int i = 0; i < totalOps; ++i) {
        oldLine[static_cast<size_t>(i)] = curOld;
        newLine[static_cast<size_t>(i)] = curNew;
        if (ops[static_cast<size_t>(i)].kind != '+')
            ++curOld;
        if (ops[static_cast<size_t>(i)].kind != '-')
            ++curNew;
    }

    QStringList result;
    result.append(QStringLiteral("--- ") + fromLabel);
    result.append(QStringLiteral("+++ ") + toLabel);

    int idx = 0;
    while (idx < totalOps) {
        if (!keep[static_cast<size_t>(idx)]) {
            ++idx;
            continue;
        }
        const int start = idx;
        int oldCount = 0;
        int newCount = 0;
        while (idx < totalOps && keep[static_cast<size_t>(idx)]) {
            if (ops[static_cast<size_t>(idx)].kind != '+')
                ++oldCount;
            if (ops[static_cast<size_t>(idx)].kind != '-')
                ++newCount;
            ++idx;
        }
        const int oldStart = oldCount == 0 ? std::max(0, oldLine[static_cast<size_t>(start)] - 1)
                                           : oldLine[static_cast<size_t>(start)];
        const int newStart = newCount == 0 ? std::max(0, newLine[static_cast<size_t>(start)] - 1)
                                           : newLine[static_cast<size_t>(start)];
        result.append(
            QStringLiteral("@@ -%1,%2 +%3,%4 @@").arg(oldStart).arg(oldCount).arg(newStart).arg(newCount));
        for (int k = start; k < idx; ++k)
            result.append(QChar::fromLatin1(ops[static_cast<size_t>(k)].kind) + ops[static_cast<size_t>(k)].line);
    }

    return result;
}

DiffStats countUnifiedDiffLines(const QString &unifiedDiff) {
    DiffStats stats;
    if (unifiedDiff.isEmpty())
        return stats;
    for (const QString &line : unifiedDiff.split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("+++")) || line.startsWith(QLatin1String("---"))
            || line.startsWith(QLatin1String("@@"))) {
            continue;
        }
        if (line.startsWith(QLatin1Char('+')))
            ++stats.added;
        else if (line.startsWith(QLatin1Char('-')))
            ++stats.removed;
    }
    return stats;
}

QString applyUnifiedPatchInMemory(const QString &baseText, const QString &unifiedDiff, bool *okOut) {
    if (okOut)
        *okOut = false;
    if (unifiedDiff.isEmpty())
        return baseText;

    const QStringList baseLines = splitLines(baseText);
    const QStringList diffLines = splitLines(unifiedDiff);

    static const QRegularExpression hunkRe(QStringLiteral("^@@ -(\\d+)(?:,(\\d+))? \\+(\\d+)(?:,(\\d+))? @@"));

    QStringList out;
    out.reserve(baseLines.size() + 16);
    int baseCursor = 0; // 0-based index into baseLines
    int i = 0;
    bool sawHunk = false;

    while (i < diffLines.size()) {
        const QString &line = diffLines.at(i);
        const auto m = hunkRe.match(line);
        if (!m.hasMatch()) {
            ++i;
            continue;
        }
        sawHunk = true;
        const int oldStart1 = m.captured(1).toInt();
        const int oldCount = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
        ++i;

        // Collect hunk body lines
        QStringList hunkLines;
        while (i < diffLines.size()) {
            const QString &hl = diffLines.at(i);
            if (hl.startsWith(QLatin1String("@@ ")) || hl.startsWith(QLatin1String("diff "))
                || hl.startsWith(QLatin1String("--- ")) || hl.startsWith(QLatin1String("+++ "))) {
                break;
            }
            if (hl.startsWith(QLatin1String("... (")) && hl.contains(QLatin1String("truncated"))) {
                // Truncated diff cannot be reconstructed reliably
                return {};
            }
            if (hl.startsWith(QLatin1Char(' ')) || hl.startsWith(QLatin1Char('-'))
                || hl.startsWith(QLatin1Char('+'))) {
                hunkLines.append(hl);
            } else if (hl.isEmpty()) {
                hunkLines.append(QStringLiteral(" "));
            } else if (hl.startsWith(QLatin1String("\\ No newline"))) {
                // ignore
            } else {
                break;
            }
            ++i;
        }

        // Extract expected old lines from hunk for exact/fuzz matching
        QStringList expectedOld;
        for (const QString &hl : hunkLines) {
            if (hl.startsWith(QLatin1Char(' ')) || hl.startsWith(QLatin1Char('-')))
                expectedOld.append(hl.mid(1));
        }

        int targetStart = (oldCount == 0) ? oldStart1 : std::max(0, oldStart1 - 1);
        auto matchesAt = [&](int pos) -> bool {
            if (pos < baseCursor || pos + expectedOld.size() > baseLines.size())
                return false;
            for (int k = 0; k < expectedOld.size(); ++k) {
                if (baseLines.at(pos + k) != expectedOld.at(k))
                    return false;
            }
            return true;
        };

        int matchedPos = -1;
        if (matchesAt(targetStart)) {
            matchedPos = targetStart;
        } else if (!expectedOld.isEmpty()) {
            // Search small window around targetStart in case stock file shifted slightly
            for (int delta = 1; delta <= 25; ++delta) {
                if (matchesAt(targetStart - delta)) {
                    matchedPos = targetStart - delta;
                    break;
                }
                if (matchesAt(targetStart + delta)) {
                    matchedPos = targetStart + delta;
                    break;
                }
            }
        } else if (targetStart >= baseCursor && targetStart <= baseLines.size()) {
            matchedPos = targetStart;
        }

        if (matchedPos < 0)
            return {};

        while (baseCursor < matchedPos)
            out.append(baseLines.at(baseCursor++));

        for (const QString &hl : hunkLines) {
            const QChar kind = hl.at(0);
            if (kind == QLatin1Char(' ')) {
                if (baseCursor < baseLines.size())
                    out.append(baseLines.at(baseCursor++));
            } else if (kind == QLatin1Char('-')) {
                if (baseCursor < baseLines.size())
                    ++baseCursor;
            } else if (kind == QLatin1Char('+')) {
                out.append(hl.mid(1));
            }
        }
    }

    if (!sawHunk)
        return {};

    while (baseCursor < baseLines.size())
        out.append(baseLines.at(baseCursor++));

    if (okOut)
        *okOut = true;
    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

} // namespace omakit
