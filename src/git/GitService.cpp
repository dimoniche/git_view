#include "git/GitService.h"

#include "git/DiffParser.h"
#include "git/LogParser.h"
#include "git/PathUtils.h"
#include "git/StatusParser.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QUrl>

namespace {

QString gitPathInRepo(const QString &repoPath, const QString &path)
{
    QString relative = PathUtils::toRepoRelativePath(repoPath, path);
    if (relative.isEmpty()) {
        relative = PathUtils::normalizeExternalPath(path);
    }
    return StatusParser::normalizeGitPath(relative);
}

QStringList pathsForDiff(const QString &statusPath)
{
    const QString normalized = StatusParser::normalizeGitPath(statusPath);
    const int arrow = normalized.indexOf(QStringLiteral(" -> "));
    if (arrow >= 0) {
        return {StatusParser::normalizeGitPath(normalized.left(arrow)),
                StatusParser::normalizeGitPath(normalized.mid(arrow + 4))};
    }
    return {normalized};
}

QStringList uniquePaths(QStringList paths)
{
    paths.removeAll(QString());
    paths.removeDuplicates();
    return paths;
}

QStringList directStagedPaths(const QString &statusPath)
{
    QStringList paths = pathsForDiff(statusPath);
    const QString normalized = StatusParser::normalizeGitPath(statusPath);

    if (!normalized.startsWith(QStringLiteral("./"))) {
        paths.append(QStringLiteral("./") + normalized);
    }

    return uniquePaths(paths);
}

// Expensive fallback: finds the exact index spelling of a path. Status output
// normally matches, so this only runs when the direct paths produced no diff.
QStringList stagedIndexCandidates(const GitProcessRunner &runner,
                                  const QString &repoPath,
                                  const QString &normalizedPath)
{
    const GitProcessResult nameResult =
        runner.run(repoPath, {QStringLiteral("diff"), QStringLiteral("--cached"),
                              QStringLiteral("--name-only"), QStringLiteral("-z")});
    if (!nameResult.success()) {
        return {};
    }

    QStringList matches;
    for (const QString &name : StatusParser::splitNulSeparated(nameResult.stdoutText)) {
        if (name.compare(normalizedPath, Qt::CaseInsensitive) == 0) {
            matches.append(name);
        }
    }
    return matches;
}

bool pathIsGitlink(const GitProcessRunner &runner,
                 const QString &repoPath,
                 const QString &path)
{
    const GitProcessResult result =
        runner.run(repoPath, {QStringLiteral("ls-files"), QStringLiteral("-s"), QStringLiteral("--"), path});
    if (!result.success() || result.stdoutText.trimmed().isEmpty()) {
        return false;
    }
    return result.stdoutText.trimmed().startsWith(QStringLiteral("160000"));
}

constexpr const char kEmptyTreeHash[] = "4b825dc642cb6eb9a060e54bf8d69288fbee4904";

bool isDetachedHeadLabel(const QString &name)
{
    return name.startsWith(QStringLiteral("(HEAD detached"));
}

struct RemoteEndpoint {
    QString protocol;
    QString host;
    bool valid = false;
};

RemoteEndpoint parseRemoteUrl(const QString &url)
{
    RemoteEndpoint endpoint;
    const QUrl parsed(url);
    if (parsed.isValid()
        && (parsed.scheme() == QStringLiteral("https")
            || parsed.scheme() == QStringLiteral("http"))) {
        endpoint.protocol = parsed.scheme();
        endpoint.host = parsed.host();
        endpoint.valid = !endpoint.host.isEmpty();
        return endpoint;
    }

    if (parsed.isValid() && parsed.scheme() == QStringLiteral("ssh")) {
        endpoint.protocol = QStringLiteral("ssh");
        endpoint.host = parsed.host();
        endpoint.valid = !endpoint.host.isEmpty();
        return endpoint;
    }

    if (url.startsWith(QStringLiteral("git@"))) {
        const int at = url.indexOf(QLatin1Char('@'));
        const int colon = url.indexOf(QLatin1Char(':'));
        if (at >= 0 && colon > at) {
            endpoint.protocol = QStringLiteral("ssh");
            endpoint.host = url.mid(at + 1, colon - at - 1);
            endpoint.valid = !endpoint.host.isEmpty();
        }
    }

    return endpoint;
}

QString credentialRequestForUrl(const QString &url)
{
    const RemoteEndpoint endpoint = parseRemoteUrl(url);
    if (!endpoint.valid) {
        return {};
    }

    return QStringLiteral("protocol=%1\nhost=%2\n\n").arg(endpoint.protocol, endpoint.host);
}

QString credentialApproveForUrl(const QString &url,
                                const QString &username,
                                const QString &password)
{
    const RemoteEndpoint endpoint = parseRemoteUrl(url);
    if (!endpoint.valid) {
        return {};
    }

    return QStringLiteral("protocol=%1\nhost=%2\nusername=%3\npassword=%4\n\n")
        .arg(endpoint.protocol, endpoint.host, username, password);
}

QString credentialPasswordFromOutput(const QString &output)
{
    for (const QString &line : output.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        if (line.startsWith(QStringLiteral("password="))) {
            return line.mid(QStringLiteral("password=").size());
        }
    }
    return {};
}

QString shellQuoteArg(const QString &arg)
{
    if (arg.isEmpty()) {
        return QStringLiteral("''");
    }

    static const QRegularExpression needsQuoting(
        QStringLiteral("[^A-Za-z0-9_@%+=:,./-]"));
    if (!needsQuoting.match(arg).hasMatch()) {
        return arg;
    }

    QString quoted = arg;
    quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

// Human-readable command shown as "Try in terminal: …", so it must be
// copy-pasteable even for paths containing spaces or quotes.
QString formatGitCommand(const QString &repoPath, const QStringList &args)
{
    QStringList parts{QStringLiteral("git"), QStringLiteral("-C"),
                      shellQuoteArg(QDir::toNativeSeparators(repoPath))};
    for (const QString &arg : args) {
        parts << shellQuoteArg(arg);
    }
    return parts.join(QLatin1Char(' '));
}

} // namespace

bool GitService::isBinaryDiffOutput(const QString &text)
{
    if (text.isEmpty()) {
        return false;
    }

    for (const QString &line : text.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith(QStringLiteral("Binary files "))
            && trimmed.endsWith(QStringLiteral(" differ"))) {
            return true;
        }
        if (trimmed.startsWith(QStringLiteral("GIT binary patch"))) {
            return true;
        }
    }
    return false;
}

bool GitService::isWorktreePathBinary(const QString &absolutePath)
{
    QFile file(absolutePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    return file.read(8192).contains('\0');
}

QString GitService::acceptDiffOutput(const QString &diff) const
{
    if (isBinaryDiffOutput(diff)) {
        m_lastDiffIsBinary = true;
        return {};
    }
    return diff;
}

GitService::GitService(GitProcessRunner runner)
    : m_runner(std::move(runner))
{
}

bool GitService::isRepository(const QString &path) const
{
    const GitProcessResult result =
        m_runner.run(path, {QStringLiteral("rev-parse"), QStringLiteral("--git-dir")});
    return result.success() && !result.stdoutText.trimmed().isEmpty();
}

QString GitService::discoverGitDir(const QString &path) const
{
    QString gitCwd = PathUtils::normalizeExternalPath(path);
    if (gitCwd.isEmpty()) {
        return {};
    }

    const QFileInfo info(gitCwd);
    if (info.exists() && info.isFile()) {
        gitCwd = info.absolutePath();
    }

    const GitProcessResult result =
        m_runner.run(gitCwd, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
    if (!result.success()) {
        setError(QStringLiteral("Not a git repository"), result);
        return {};
    }
    return result.stdoutText.trimmed();
}

GitProcessResult GitService::initRepository(const QString &path,
                                            const QString &initialBranch) const
{
    m_lastError.clear();

    const QString trimmedPath = path.trimmed();
    if (trimmedPath.isEmpty()) {
        m_lastError = QStringLiteral("Repository path is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("init")};
    const QString branch = initialBranch.trimmed();
    if (!branch.isEmpty()) {
        args << QStringLiteral("-b") << branch;
    }

    const GitProcessResult result = m_runner.run(trimmedPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git init failed"), result);
    }
    return result;
}

std::vector<Commit> GitService::logAll(const QString &repoPath, int maxCount,
                                       const QString &messageFilter) const
{
    return runLog(repoPath, {QStringLiteral("--all")}, maxCount, messageFilter);
}

std::vector<Commit> GitService::logBranch(const QString &repoPath,
                                          const QString &branch,
                                          int maxCount,
                                          const QString &messageFilter) const
{
    if (isDetachedHeadLabel(branch)) {
        return runLog(repoPath, {QStringLiteral("HEAD")}, maxCount, messageFilter);
    }
    return runLog(repoPath, {branch}, maxCount, messageFilter);
}

std::vector<Commit> GitService::runLog(const QString &repoPath,
                                       const QStringList &extraArgs,
                                       int maxCount,
                                       const QString &messageFilter) const
{
    m_lastError.clear();

    QStringList args;
    args << QStringLiteral("log") << extraArgs
         << QStringLiteral("--topo-order")
         << QStringLiteral("-n")
         << QString::number(maxCount)
         << QStringLiteral("--format=%H%x09%P%x09%an%x09%ad%x09%s")
         << QStringLiteral("--date=iso-strict");

    const QString filter = messageFilter.trimmed();
    if (!filter.isEmpty()) {
        // Fixed strings: users type plain text, not regexes. Messages are
        // matched case-insensitively, like GitHub's commit search.
        args << QStringLiteral("-i")
             << QStringLiteral("--fixed-strings")
             << QStringLiteral("--grep=") + filter;
    }

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git log failed"), result);
        return {};
    }

    return LogParser::parseLogOutput(result.stdoutText);
}

int GitService::commitCount(const QString &repoPath, const QString &branch,
                            const QString &messageFilter) const
{
    QStringList args{QStringLiteral("rev-list"), QStringLiteral("--count")};
    const QString trimmed = branch.trimmed();
    if (trimmed.isEmpty() || isDetachedHeadLabel(trimmed)) {
        args << QStringLiteral("--all");
    } else {
        args << trimmed;
    }

    const QString filter = messageFilter.trimmed();
    if (!filter.isEmpty()) {
        args << QStringLiteral("-i")
             << QStringLiteral("--fixed-strings")
             << QStringLiteral("--grep=") + filter;
    }

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        return 0;
    }

    bool ok = false;
    const int count = result.stdoutText.trimmed().toInt(&ok);
    return ok ? count : 0;
}

std::vector<Branch> GitService::branches(const QString &repoPath,
                                         const QString &knownCurrentBranch) const
{
    m_lastError.clear();
    std::vector<Branch> list;

    const QString current =
        knownCurrentBranch.isEmpty() ? currentBranch(repoPath) : knownCurrentBranch;
    const bool detached = (current == QLatin1String("HEAD"));
    QString headHash;
    if (detached) {
        const GitProcessResult headResult =
            m_runner.run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
        if (headResult.success()) {
            headHash = headResult.stdoutText.trimmed();
        }
    }

    QStringList args;
    args << QStringLiteral("for-each-ref")
         << QStringLiteral("refs/heads")
         << QStringLiteral("refs/remotes")
         << QStringLiteral("--format=%(refname:short)|%(objectname)");

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git branch failed"), result);
        return list;
    }

    const QStringList remoteNames = remotes(repoPath);

    QHash<QString, QString> upstreamByBranch;
    const GitProcessResult upstreamResult = m_runner.run(
        repoPath, {QStringLiteral("for-each-ref"), QStringLiteral("refs/heads/"),
                   QStringLiteral("--format=%(refname:short)|%(upstream:short)")});
    if (upstreamResult.success()) {
        for (QString line :
             upstreamResult.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            line = line.trimmed();
            const int sep = line.indexOf(QLatin1Char('|'));
            if (sep < 0) {
                continue;
            }
            const QString name = line.left(sep).trimmed();
            const QString upstream = line.mid(sep + 1).trimmed();
            if (!name.isEmpty() && !upstream.isEmpty()) {
                upstreamByBranch.insert(name, upstream);
            }
        }
    }

    const QStringList lines = result.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (QString line : lines) {
        line = line.trimmed();
        const int sep = line.indexOf(QLatin1Char('|'));
        if (sep < 0) {
            continue;
        }

        Branch branch;
        branch.name = line.left(sep).trimmed();
        if (isDetachedHeadLabel(branch.name)) {
            continue;
        }
        if (remoteNames.contains(branch.name) || branch.name.endsWith(QStringLiteral("/HEAD"))) {
            continue;
        }
        branch.tipHash = line.mid(sep + 1).trimmed();
        for (const QString &remote : remoteNames) {
            if (!remote.isEmpty() && branch.name.startsWith(remote + QLatin1Char('/'))) {
                branch.isRemote = true;
                break;
            }
        }
        if (!branch.isRemote) {
            branch.upstream = upstreamByBranch.value(branch.name);
        }
        branch.isCurrent =
            !detached && (branch.name == current);
        if (detached && !headHash.isEmpty() && branch.tipHash == headHash && !branch.isRemote) {
            branch.isCurrent = true;
        }
        list.push_back(std::move(branch));
    }

    return list;
}

std::vector<Tag> GitService::tags(const QString &repoPath) const
{
    m_lastError.clear();
    std::vector<Tag> list;

    const GitProcessResult result = m_runner.run(
        repoPath, {QStringLiteral("for-each-ref"), QStringLiteral("refs/tags"),
                   QStringLiteral("--format=%(refname:short)|%(objecttype)|%(objectname)")});
    if (!result.success()) {
        setError(QStringLiteral("git tag failed"), result);
        return list;
    }

    const QStringList lines = result.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (QString line : lines) {
        line = line.trimmed();
        const int firstSep = line.indexOf(QLatin1Char('|'));
        if (firstSep < 0) {
            continue;
        }
        const int secondSep = line.indexOf(QLatin1Char('|'), firstSep + 1);
        if (secondSep < 0) {
            continue;
        }

        Tag tag;
        tag.name = line.left(firstSep).trimmed();
        const QString objectType = line.mid(firstSep + 1, secondSep - firstSep - 1).trimmed();
        const QString objectName = line.mid(secondSep + 1).trimmed();
        if (tag.name.isEmpty() || objectName.isEmpty()) {
            continue;
        }

        if (objectType == QLatin1String("tag")) {
            const GitProcessResult commitResult = m_runner.run(
                repoPath, {QStringLiteral("rev-parse"), QStringLiteral("refs/tags/") + tag.name
                           + QStringLiteral("^{commit}")});
            if (!commitResult.success()) {
                continue;
            }
            tag.tipHash = commitResult.stdoutText.trimmed();
        } else {
            tag.tipHash = objectName;
        }

        if (!tag.tipHash.isEmpty()) {
            list.push_back(std::move(tag));
        }
    }

    std::sort(list.begin(), list.end(), [](const Tag &a, const Tag &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return list;
}

QString GitService::currentBranch(const QString &repoPath) const
{
    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("branch"), QStringLiteral("--show-current")});
    if (result.success()) {
        const QString branch = result.stdoutText.trimmed();
        if (!branch.isEmpty()) {
            return branch;
        }
    }

    const GitProcessResult head =
        m_runner.run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"),
                                QStringLiteral("HEAD")});
    if (head.success()) {
        return head.stdoutText.trimmed();
    }
    return {};
}

bool GitService::isPseudoDetachedBranchName(const QString &name)
{
    return isDetachedHeadLabel(name);
}

QString GitService::displayBranchName(const QString &repoPath,
                                      const QString &knownCurrentBranch) const
{
    const QString branch =
        knownCurrentBranch.isEmpty() ? currentBranch(repoPath) : knownCurrentBranch;
    if (branch != QLatin1String("HEAD")) {
        return branch;
    }

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("name-rev"), QStringLiteral("--name-only"),
                                  QStringLiteral("HEAD")});
    if (!result.success()) {
        return QStringLiteral("HEAD (detached)");
    }

    QString name = result.stdoutText.trimmed();
    if (name.startsWith(QStringLiteral("remotes/"))) {
        name = name.mid(QStringLiteral("remotes/").size());
    } else if (name.startsWith(QStringLiteral("tags/"))) {
        name = name.mid(QStringLiteral("tags/").size());
    }
    return QStringLiteral("%1 (detached)").arg(name);
}

BranchSyncCounts GitService::currentBranchSyncCounts(const QString &repoPath,
                                                    const QString &knownBranch) const
{
    BranchSyncCounts counts;

    const QString branch = knownBranch.isEmpty() ? currentBranch(repoPath) : knownBranch;
    if (branch.isEmpty() || branch == QLatin1String("HEAD")) {
        return counts;
    }

    auto parseCountLine = [](const QString &text, BranchSyncCounts *out) -> bool {
        const QStringList parts =
            text.trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (parts.size() < 2) {
            return false;
        }
        bool behindOk = false;
        bool aheadOk = false;
        const int behind = parts.at(0).toInt(&behindOk);
        const int ahead = parts.at(1).toInt(&aheadOk);
        if (!behindOk || !aheadOk) {
            return false;
        }
        out->behind = behind;
        out->ahead = ahead;
        out->valid = true;
        return true;
    };

    const QStringList revListBase{QStringLiteral("rev-list"), QStringLiteral("--left-right"),
                                  QStringLiteral("--count")};

    const GitProcessResult upstreamRef = m_runner.run(
        repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("@{u}")});

    QString compareSpec = QStringLiteral("@{u}...HEAD");
    if (upstreamRef.success()) {
        counts.upstream = upstreamRef.stdoutText.trimmed();
    }

    GitProcessResult range =
        m_runner.run(repoPath, revListBase + QStringList{compareSpec});
    if (range.success() && parseCountLine(range.stdoutText, &counts)) {
        return counts;
    }

    counts = BranchSyncCounts{};
    const QString remote = defaultRemote(repoPath);
    if (remote.isEmpty()) {
        return counts;
    }

    const QString remoteBranch = remote + QLatin1Char('/') + branch;
    const GitProcessResult verify = m_runner.run(
        repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                   QStringLiteral("refs/remotes/") + remoteBranch});
    if (!verify.success()) {
        return counts;
    }

    compareSpec = remoteBranch + QStringLiteral("...HEAD");
    range = m_runner.run(repoPath, revListBase + QStringList{compareSpec});
    if (!range.success() || !parseCountLine(range.stdoutText, &counts)) {
        counts = BranchSyncCounts{};
        return counts;
    }

    counts.upstream = remoteBranch;
    return counts;
}

bool GitService::hasUncommittedChanges(const QString &repoPath) const
{
    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("status"), QStringLiteral("--porcelain")});
    if (!result.success()) {
        return false;
    }
    return !result.stdoutText.trimmed().isEmpty();
}

bool GitService::hasStagedChanges(const QString &repoPath) const
{
    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("diff"), QStringLiteral("--cached"),
                                QStringLiteral("--quiet")});
    return result.exitCode == 1;
}

GitProcessResult GitService::stageAll(const QString &repoPath) const
{
    m_lastError.clear();
    const GitProcessResult result = m_runner.run(repoPath, {QStringLiteral("add"), QStringLiteral("-A")});
    if (!result.success()) {
        setError(QStringLiteral("git add failed"), result);
    }
    return result;
}

GitProcessResult GitService::stagePaths(const QString &repoPath, const QStringList &paths) const
{
    m_lastError.clear();

    QStringList gitPaths;
    for (const QString &statusPath : paths) {
        if (statusPath.trimmed().isEmpty()) {
            continue;
        }
        gitPaths.append(pathsForDiff(statusPath));
    }
    gitPaths = uniquePaths(gitPaths);
    if (gitPaths.isEmpty()) {
        m_lastError = QStringLiteral("No file paths to stage");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("add"), QStringLiteral("--")};
    args.append(gitPaths);
    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git add failed"), result);
    }
    return result;
}

GitProcessResult GitService::unstagePaths(const QString &repoPath, const QStringList &paths) const
{
    m_lastError.clear();

    QStringList gitPaths;
    for (const QString &statusPath : paths) {
        if (statusPath.trimmed().isEmpty()) {
            continue;
        }
        gitPaths.append(pathsForDiff(statusPath));
    }
    gitPaths = uniquePaths(gitPaths);
    if (gitPaths.isEmpty()) {
        m_lastError = QStringLiteral("No file paths to unstage");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("restore"), QStringLiteral("--staged"), QStringLiteral("--")};
    args.append(gitPaths);
    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git restore --staged failed"), result);
    }
    return result;
}

GitProcessResult GitService::discardAllChanges(const QString &repoPath) const
{
    m_lastError.clear();

    const GitProcessResult reset =
        m_runner.run(repoPath, {QStringLiteral("reset"), QStringLiteral("--hard"), QStringLiteral("HEAD")});
    if (!reset.success()) {
        setError(QStringLiteral("git reset --hard failed"), reset);
        return reset;
    }

    const GitProcessResult clean =
        m_runner.run(repoPath, {QStringLiteral("clean"), QStringLiteral("-fd")});
    if (!clean.success()) {
        setError(QStringLiteral("git clean failed"), clean);
    }
    return clean;
}

GitProcessResult GitService::discardFileChanges(const QString &repoPath,
                                              const WorkingTreeChange &change) const
{
    m_lastError.clear();

    const QStringList paths = pathsForDiff(change.path);
    if (paths.isEmpty()) {
        m_lastError = QStringLiteral("File path is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const QString &primaryPath = paths.front();

    if (change.isUntracked()) {
        QStringList args{QStringLiteral("clean"), QStringLiteral("-ff"), QStringLiteral("-d"),
                         QStringLiteral("--")};
        args.append(paths);
        const GitProcessResult result = m_runner.run(repoPath, args);
        if (!result.success()) {
            setError(QStringLiteral("git clean failed"), result);
        }
        return result;
    }

    if (pathIsGitlink(m_runner, repoPath, primaryPath)) {
        const QString subRepoPath = QDir(repoPath).filePath(primaryPath);
        if (isRepository(subRepoPath)) {
            GitProcessResult subReset =
                m_runner.run(subRepoPath, {QStringLiteral("reset"), QStringLiteral("--hard"),
                                           QStringLiteral("HEAD")});
            if (!subReset.success()) {
                setError(QStringLiteral("git reset in nested repository failed"), subReset);
                return subReset;
            }
            m_runner.run(subRepoPath, {QStringLiteral("clean"), QStringLiteral("-fd")});
        }

        QStringList restoreArgs{QStringLiteral("restore"), QStringLiteral("--source=HEAD"),
                                QStringLiteral("--staged"), QStringLiteral("--worktree"),
                                QStringLiteral("--")};
        restoreArgs.append(paths);
        const GitProcessResult result = m_runner.run(repoPath, restoreArgs);
        if (!result.success()) {
            setError(QStringLiteral("git restore failed"), result);
        }
        return result;
    }

    QStringList args{QStringLiteral("restore"), QStringLiteral("--source=HEAD"),
                     QStringLiteral("--staged"), QStringLiteral("--worktree"), QStringLiteral("--")};
    args.append(paths);
    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git restore failed"), result);
    }
    return result;
}

GitProcessResult GitService::addToGitignore(const QString &repoPath, const QString &path) const
{
    m_lastError.clear();

    const QString normalized = StatusParser::normalizeGitPath(path);
    if (normalized.isEmpty()) {
        m_lastError = QStringLiteral("File path is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QString pattern = normalized;
    const QFileInfo pathInfo(QDir(repoPath).filePath(pattern));
    if (pathInfo.exists() && pathInfo.isDir() && !pattern.endsWith(QLatin1Char('/'))) {
        pattern += QLatin1Char('/');
    }

    const QString gitignorePath = QDir(repoPath).filePath(QStringLiteral(".gitignore"));
    QString content;
    if (QFile::exists(gitignorePath)) {
        QFile readFile(gitignorePath);
        if (!readFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            m_lastError = QStringLiteral("Could not read .gitignore");
            GitProcessResult result;
            result.exitCode = 1;
            return result;
        }
        content = QString::fromUtf8(readFile.readAll());
    }

    const auto lineMatchesPattern = [&](const QString &line) {
        const QString trimmed = line.trimmed();
        return trimmed == pattern || trimmed == normalized;
    };

    for (const QString &line : content.split(QLatin1Char('\n'), Qt::KeepEmptyParts)) {
        if (lineMatchesPattern(line)) {
            GitProcessResult result;
            result.exitCode = 0;
            return result;
        }
    }

    if (!content.isEmpty() && !content.endsWith(QLatin1Char('\n'))) {
        content += QLatin1Char('\n');
    }
    content += pattern + QLatin1Char('\n');

    QFile writeFile(gitignorePath);
    if (!writeFile.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        m_lastError = QStringLiteral("Could not write .gitignore");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }
    writeFile.write(content.toUtf8());

    const WorkingTreeChange change = changeForPath(repoPath, path);
    if (!change.isUntracked()) {
        QStringList args{QStringLiteral("rm"), QStringLiteral("--cached"), QStringLiteral("-r"),
                         QStringLiteral("--")};
        args.append(pathsForDiff(path));
        const GitProcessResult result = m_runner.run(repoPath, args);
        if (!result.success()) {
            setError(QStringLiteral("git rm --cached failed"), result);
        }
        return result;
    }

    GitProcessResult result;
    result.exitCode = 0;
    return result;
}

bool GitService::branchExists(const QString &repoPath, const QString &name) const
{
    if (name.isEmpty()) {
        return false;
    }

    GitProcessResult local =
        m_runner.run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                QStringLiteral("--quiet"), QStringLiteral("refs/heads/") + name});
    if (local.success()) {
        return true;
    }

    const GitProcessResult any =
        m_runner.run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                QStringLiteral("--quiet"), name});
    return any.success();
}

QString GitService::validateBranchName(const QString &repoPath, const QString &name) const
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("Branch name is empty");
    }
    if (trimmed.contains(QLatin1Char(' '))) {
        return QStringLiteral("Branch name cannot contain spaces");
    }
    if (trimmed.contains(QStringLiteral(".."))) {
        return QStringLiteral("Branch name cannot contain '..'");
    }
    if (trimmed.startsWith(QLatin1Char('/')) || trimmed.endsWith(QLatin1Char('/'))
        || trimmed.contains(QStringLiteral("//"))) {
        return QStringLiteral("Invalid branch name");
    }

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("check-ref-format"), QStringLiteral("--branch"), trimmed});
    if (!result.success()) {
        const QString detail = result.stderrText.trimmed();
        return detail.isEmpty() ? QStringLiteral("Invalid branch name") : detail;
    }
    return {};
}

GitProcessResult GitService::createBranch(const QString &repoPath,
                                          const QString &name,
                                          const QString &startPoint) const
{
    m_lastError.clear();

    const QString validation = validateBranchName(repoPath, name);
    if (!validation.isEmpty()) {
        m_lastError = validation;
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    if (branchExists(repoPath, name.trimmed())) {
        m_lastError = QStringLiteral("Branch already exists: %1").arg(name.trimmed());
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("branch"), name.trimmed()};
    if (!startPoint.trimmed().isEmpty()) {
        args << startPoint.trimmed();
    }

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git branch failed"), result);
    }
    return result;
}

GitProcessResult GitService::checkoutBranch(const QString &repoPath, const QString &name) const
{
    m_lastError.clear();

    const QString trimmed = name.trimmed();
    if (isDetachedHeadLabel(trimmed)) {
        m_lastError = QStringLiteral("Not a branch: %1").arg(trimmed);
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const int slash = trimmed.indexOf(QLatin1Char('/'));
    if (slash > 0) {
        const QString remote = trimmed.left(slash);
        if (remotes(repoPath).contains(remote)) {
            const QString localName = trimmed.mid(slash + 1);
            if (branchExists(repoPath, localName)) {
                const GitProcessResult result =
                    m_runner.run(repoPath, {QStringLiteral("checkout"), localName});
                if (!result.success()) {
                    setError(QStringLiteral("git checkout failed"), result);
                }
                return result;
            }

            const GitProcessResult result =
                m_runner.run(repoPath, {QStringLiteral("checkout"), QStringLiteral("-b"), localName,
                                        QStringLiteral("--track"), trimmed});
            if (!result.success()) {
                setError(QStringLiteral("git checkout failed"), result);
            }
            return result;
        }
    }

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("checkout"), trimmed});
    if (!result.success()) {
        setError(QStringLiteral("git checkout failed"), result);
    }
    return result;
}

GitProcessResult GitService::checkoutCommit(const QString &repoPath, const QString &hash) const
{
    m_lastError.clear();

    const QString trimmed = hash.trimmed();
    if (trimmed.isEmpty()) {
        m_lastError = QStringLiteral("Commit hash is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("checkout"), QStringLiteral("--detach"), trimmed});
    if (!result.success()) {
        setError(QStringLiteral("git checkout failed"), result);
    }
    return result;
}

QString GitService::headHash(const QString &repoPath) const
{
    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    if (!result.success()) {
        setError(QStringLiteral("git rev-parse HEAD failed"), result);
        return {};
    }
    return result.stdoutText.trimmed();
}

GitProcessResult GitService::createBranchAndCheckout(const QString &repoPath,
                                                       const QString &name,
                                                       const QString &startPoint) const
{
    m_lastError.clear();

    const QString validation = validateBranchName(repoPath, name);
    if (!validation.isEmpty()) {
        m_lastError = validation;
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    if (branchExists(repoPath, name.trimmed())) {
        m_lastError = QStringLiteral("Branch already exists: %1").arg(name.trimmed());
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("checkout"), QStringLiteral("-b"), name.trimmed()};
    if (!startPoint.trimmed().isEmpty()) {
        args << startPoint.trimmed();
    }

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git checkout -b failed"), result);
    }
    return result;
}

GitProcessResult GitService::deleteBranch(const QString &repoPath,
                                          const QString &branchName,
                                          bool isRemote,
                                          bool force) const
{
    m_lastError.clear();

    const QString trimmed = branchName.trimmed();
    if (trimmed.isEmpty()) {
        m_lastError = QStringLiteral("Branch name is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    if (trimmed == currentBranch(repoPath)) {
        m_lastError = QStringLiteral("Cannot delete the current branch");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    if (isRemote) {
        const int slash = trimmed.indexOf(QLatin1Char('/'));
        if (slash <= 0) {
            m_lastError = QStringLiteral("Invalid remote branch name: %1").arg(trimmed);
            GitProcessResult result;
            result.exitCode = 1;
            return result;
        }

        const QString remote = trimmed.left(slash);
        const QString name = trimmed.mid(slash + 1);
        const GitProcessResult result =
            m_runner.run(repoPath, {QStringLiteral("push"), remote, QStringLiteral("--delete"), name});
        if (!result.success()) {
            setError(QStringLiteral("git push --delete failed"), result);
        }
        return result;
    }

    QStringList args{QStringLiteral("branch")};
    args << (force ? QStringLiteral("-D") : QStringLiteral("-d")) << trimmed;
    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git branch delete failed"), result);
    }
    return result;
}

QStringList GitService::remotes(const QString &repoPath) const
{
    const GitProcessResult result = m_runner.run(repoPath, {QStringLiteral("remote")});
    if (!result.success()) {
        return {};
    }

    QStringList names =
        result.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (QString &name : names) {
        name = name.trimmed();
    }
    return names;
}

QString GitService::defaultRemote(const QString &repoPath) const
{
    const QStringList names = remotes(repoPath);
    if (names.contains(QStringLiteral("origin"))) {
        return QStringLiteral("origin");
    }
    if (!names.isEmpty()) {
        return names.front();
    }
    return {};
}

std::vector<GitRemote> GitService::listRemotes(const QString &repoPath) const
{
    std::vector<GitRemote> list;
    for (const QString &name : remotes(repoPath)) {
        GitRemote remote;
        remote.name = name;

        const GitProcessResult fetchUrl =
            m_runner.run(repoPath, {QStringLiteral("remote"), QStringLiteral("get-url"), name});
        if (fetchUrl.success()) {
            remote.fetchUrl = fetchUrl.stdoutText.trimmed();
        }

        const GitProcessResult pushUrl = m_runner.run(
            repoPath, {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("--push"),
                       name});
        if (pushUrl.success()) {
            const QString push = pushUrl.stdoutText.trimmed();
            if (!push.isEmpty() && push != remote.fetchUrl) {
                remote.pushUrl = push;
            }
        }

        list.push_back(std::move(remote));
    }
    return list;
}

QString GitService::validateRemoteName(const QString &name) const
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("Remote name is empty");
    }
    if (trimmed.contains(QLatin1Char(' '))) {
        return QStringLiteral("Remote name cannot contain spaces");
    }
    if (trimmed.contains(QLatin1String(".."))) {
        return QStringLiteral("Remote name cannot contain \"..\"");
    }
    return {};
}

GitProcessResult GitService::addRemote(const QString &repoPath,
                                       const QString &name,
                                       const QString &url) const
{
    m_lastError.clear();

    const QString validation = validateRemoteName(name);
    if (!validation.isEmpty()) {
        m_lastError = validation;
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const QString trimmedUrl = url.trimmed();
    if (trimmedUrl.isEmpty()) {
        m_lastError = QStringLiteral("Remote URL is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const QString trimmedName = name.trimmed();
    if (remotes(repoPath).contains(trimmedName)) {
        m_lastError = QStringLiteral("Remote \"%1\" already exists").arg(trimmedName);
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result = m_runner.run(
        repoPath, {QStringLiteral("remote"), QStringLiteral("add"), trimmedName, trimmedUrl});
    if (!result.success()) {
        setError(QStringLiteral("git remote add failed"), result);
    }
    return result;
}

GitProcessResult GitService::removeRemote(const QString &repoPath, const QString &name) const
{
    m_lastError.clear();

    const QString trimmedName = name.trimmed();
    if (trimmedName.isEmpty()) {
        m_lastError = QStringLiteral("Remote name is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("remote"), QStringLiteral("remove"), trimmedName});
    if (!result.success()) {
        setError(QStringLiteral("git remote remove failed"), result);
    }
    return result;
}

GitProcessResult GitService::setRemoteUrl(const QString &repoPath,
                                          const QString &name,
                                          const QString &url,
                                          bool push) const
{
    m_lastError.clear();

    const QString trimmedName = name.trimmed();
    const QString trimmedUrl = url.trimmed();
    if (trimmedName.isEmpty() || trimmedUrl.isEmpty()) {
        m_lastError = QStringLiteral("Remote name or URL is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("remote"), QStringLiteral("set-url")};
    if (push) {
        args << QStringLiteral("--push");
    }
    args << trimmedName << trimmedUrl;

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git remote set-url failed"), result);
    }
    return result;
}

GitProcessResult GitService::publishBranch(const QString &repoPath,
                                           const QString &branchName,
                                           const QString &remote,
                                           GitProcessRunner::CancelFlag cancel) const
{
    m_lastError.clear();

    const QString trimmedBranch = branchName.trimmed();
    const QString trimmedRemote = remote.trimmed();
    if (trimmedBranch.isEmpty() || trimmedRemote.isEmpty()) {
        m_lastError = QStringLiteral("Branch or remote name is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result =
        m_runner.run(repoPath,
                     {QStringLiteral("push"), QStringLiteral("-u"), trimmedRemote, trimmedBranch},
                     cancel);
    if (!result.success()) {
        setError(QStringLiteral("git push -u failed"), result);
    }
    return result;
}

GitProcessResult GitService::pushBranch(const QString &repoPath,
                                        const QString &branchName,
                                        const QString &remote,
                                        bool forceWithLease,
                                        GitProcessRunner::CancelFlag cancel) const
{
    m_lastError.clear();

    const QString trimmedBranch = branchName.trimmed();
    const QString trimmedRemote = remote.trimmed();
    if (trimmedBranch.isEmpty() || trimmedRemote.isEmpty()) {
        m_lastError = QStringLiteral("Branch or remote name is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("push")};
    if (forceWithLease) {
        args << QStringLiteral("--force-with-lease");
    }
    args << trimmedRemote << trimmedBranch;

    const GitProcessResult result = m_runner.run(repoPath, args, cancel);
    if (!result.success()) {
        setError(QStringLiteral("git push failed"), result);
    }
    return result;
}

GitProcessResult GitService::pullBranch(const QString &repoPath,
                                        const QString &remote,
                                        const QString &branchName,
                                        GitProcessRunner::CancelFlag cancel) const
{
    m_lastError.clear();

    const QString trimmedRemote = remote.trimmed();
    const QString trimmedBranch = branchName.trimmed();
    if (trimmedRemote.isEmpty()) {
        m_lastError = QStringLiteral("Remote name is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("pull"), QStringLiteral("--prune"), trimmedRemote};
    if (!trimmedBranch.isEmpty()) {
        args << trimmedBranch;
    }

    const GitProcessResult result = m_runner.run(repoPath, args, cancel);
    if (!result.success()) {
        setError(QStringLiteral("git pull failed"), result);
    }
    return result;
}

GitProcessResult GitService::fetchAll(const QString &repoPath,
                                      GitProcessRunner::CancelFlag cancel) const
{
    m_lastError.clear();

    const GitProcessResult result =
        m_runner.run(repoPath,
                     {QStringLiteral("fetch"), QStringLiteral("--all"), QStringLiteral("--prune")},
                     cancel);
    if (!result.success()) {
        setError(QStringLiteral("git fetch failed"), result);
    }
    return result;
}

GitProcessResult GitService::fetchRemote(const QString &repoPath, const QString &remote,
                                         GitProcessRunner::CancelFlag cancel) const
{
    m_lastError.clear();

    const QString trimmedRemote = remote.trimmed();
    if (trimmedRemote.isEmpty()) {
        m_lastError = QStringLiteral("Remote name is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("fetch"), QStringLiteral("--prune"), trimmedRemote},
                     cancel);
    if (!result.success()) {
        setError(QStringLiteral("git fetch failed"), result);
    }
    return result;
}

QString GitService::configValue(const QString &repoPath, const QString &key) const
{
    m_lastError.clear();

    const GitProcessResult result = m_runner.run(repoPath, {QStringLiteral("config"), key});
    if (!result.success()) {
        return {};
    }
    return result.stdoutText.trimmed();
}

bool GitService::hasCredentialHelperConfigured(const QString &repoPath) const
{
    return !configValue(repoPath, QStringLiteral("credential.helper")).isEmpty();
}

bool GitService::hasUserIdentity(const QString &repoPath) const
{
    return !configValue(repoPath, QStringLiteral("user.name")).isEmpty()
           && !configValue(repoPath, QStringLiteral("user.email")).isEmpty();
}

bool GitService::isCommitIdentityError(const GitProcessResult &result)
{
    const QString text = result.stderrText + result.stdoutText;
    return text.contains(QStringLiteral("Author identity unknown"))
           || text.contains(QStringLiteral("Please tell me who you are"))
           || text.contains(QStringLiteral("unable to auto-detect email address"));
}

GitProcessResult GitService::setUserIdentity(const QString &repoPath,
                                             const QString &name,
                                             const QString &email,
                                             bool global) const
{
    m_lastError.clear();

    const QString trimmedName = name.trimmed();
    const QString trimmedEmail = email.trimmed();
    if (trimmedName.isEmpty()) {
        m_lastError = QStringLiteral("Author name is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }
    if (trimmedEmail.isEmpty()) {
        m_lastError = QStringLiteral("Author email is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    auto configArgs = [global](const QString &key, const QString &value) {
        QStringList args{QStringLiteral("config")};
        if (global) {
            args << QStringLiteral("--global");
        }
        args << key << value;
        return args;
    };

    const GitProcessResult nameResult =
        m_runner.run(repoPath, configArgs(QStringLiteral("user.name"), trimmedName));
    if (!nameResult.success()) {
        setError(QStringLiteral("git config user.name failed"), nameResult);
        return nameResult;
    }

    const GitProcessResult emailResult =
        m_runner.run(repoPath, configArgs(QStringLiteral("user.email"), trimmedEmail));
    if (!emailResult.success()) {
        setError(QStringLiteral("git config user.email failed"), emailResult);
        return emailResult;
    }

    return emailResult;
}

QString GitService::remoteUrl(const QString &repoPath, const QString &remote, bool pushUrl) const
{
    m_lastError.clear();

    QStringList args{QStringLiteral("remote"), QStringLiteral("get-url")};
    if (pushUrl) {
        args << QStringLiteral("--push");
    }
    args << remote.trimmed();

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git remote get-url failed"), result);
        return {};
    }
    return result.stdoutText.trimmed();
}

bool GitService::isHttpsRemoteUrl(const QString &url)
{
    return url.startsWith(QStringLiteral("https://")) || url.startsWith(QStringLiteral("http://"));
}

bool GitService::isRemoteAuthError(const GitProcessResult &result)
{
    const QString text = result.stderrText + result.stdoutText;
    return text.contains(QStringLiteral("Authentication failed"), Qt::CaseInsensitive)
           || text.contains(QStringLiteral("could not read Username"), Qt::CaseInsensitive)
           || text.contains(QStringLiteral("could not read Password"), Qt::CaseInsensitive)
           || text.contains(QStringLiteral("Invalid username or password"), Qt::CaseInsensitive)
           || text.contains(QStringLiteral("Permission denied (publickey)"), Qt::CaseInsensitive)
           || text.contains(QStringLiteral("terminal prompts disabled"), Qt::CaseInsensitive)
           || text.contains(QStringLiteral("HTTP Basic: Access denied"), Qt::CaseInsensitive)
           || text.contains(QStringLiteral("Support for password authentication was removed"),
                            Qt::CaseInsensitive)
           || text.contains(QStringLiteral("access denied"), Qt::CaseInsensitive);
}

GitProcessResult GitService::probeRemote(const QString &repoPath, const QString &remote,
                                         GitProcessRunner::CancelFlag cancel) const
{
    m_lastError.clear();

    const QString trimmedRemote = remote.trimmed();
    if (trimmedRemote.isEmpty()) {
        m_lastError = QStringLiteral("Remote name is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result =
        m_runner.run(repoPath,
                     {QStringLiteral("ls-remote"), trimmedRemote, QStringLiteral("HEAD")}, cancel);
    if (!result.success()) {
        setError(QStringLiteral("git ls-remote failed"), result);
    }
    return result;
}

bool GitService::hasRemoteCredentials(const QString &repoPath, const QString &url) const
{
    if (!isHttpsRemoteUrl(url)) {
        return false;
    }

    const QString request = credentialRequestForUrl(url);
    if (request.isEmpty()) {
        return false;
    }

    const GitProcessResult result = m_runner.runWithInput(
        repoPath, {QStringLiteral("credential"), QStringLiteral("fill")}, request.toUtf8());
    if (!result.success()) {
        return false;
    }

    return !credentialPasswordFromOutput(result.stdoutText).isEmpty();
}

GitProcessResult GitService::storeRemoteCredentials(const QString &repoPath,
                                                    const QString &url,
                                                    const QString &username,
                                                    const QString &password) const
{
    m_lastError.clear();

    const QString trimmedUser = username.trimmed();
    const QString trimmedPassword = password.trimmed();
    if (trimmedUser.isEmpty()) {
        m_lastError = QStringLiteral("Username is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }
    if (trimmedPassword.isEmpty()) {
        m_lastError = QStringLiteral("Token is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const QString request = credentialApproveForUrl(url, trimmedUser, trimmedPassword);
    if (request.isEmpty()) {
        m_lastError = QStringLiteral("Unsupported remote URL");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    if (!hasCredentialHelperConfigured(repoPath)) {
        // Scope the helper to this repository: writing --global would silently
        // change the user's git setup for every other repository.
        const GitProcessResult helperResult = m_runner.run(
            repoPath,
            {QStringLiteral("config"), QStringLiteral("--local"),
             QStringLiteral("credential.helper"), QStringLiteral("store")});
        if (!helperResult.success()) {
            setError(QStringLiteral("git config credential.helper failed"), helperResult);
            return helperResult;
        }
    }

    const GitProcessResult result = m_runner.runWithInput(
        repoPath, {QStringLiteral("credential"), QStringLiteral("approve")}, request.toUtf8());
    if (!result.success()) {
        setError(QStringLiteral("git credential approve failed"), result);
    }
    return result;
}

GitProcessResult GitService::commit(const QString &repoPath, const QString &message) const
{
    m_lastError.clear();

    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty()) {
        m_lastError = QStringLiteral("Commit message is empty");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("commit"), QStringLiteral("-m"), trimmed});
    if (!result.success()) {
        setError(QStringLiteral("git commit failed"), result);
    }
    return result;
}

GitProcessResult GitService::amendCommit(const QString &repoPath,
                                         const QString &message,
                                         bool noEdit) const
{
    m_lastError.clear();

    QStringList args{QStringLiteral("commit"), QStringLiteral("--amend")};
    if (noEdit) {
        args << QStringLiteral("--no-edit");
    } else {
        const QString trimmed = message.trimmed();
        if (trimmed.isEmpty()) {
            m_lastError = QStringLiteral("Commit message is empty");
            GitProcessResult result;
            result.exitCode = 1;
            return result;
        }
        args << QStringLiteral("-m") << trimmed;
    }

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git commit --amend failed"), result);
    }
    return result;
}

bool GitService::hasCommits(const QString &repoPath) const
{
    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                QStringLiteral("HEAD")});
    return result.success();
}

bool GitService::hasParentCommit(const QString &repoPath) const
{
    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                QStringLiteral("HEAD~1")});
    return result.success();
}

GitProcessResult GitService::undoLastCommit(const QString &repoPath, UndoCommitMode mode) const
{
    m_lastError.clear();

    if (!hasParentCommit(repoPath)) {
        m_lastError = QStringLiteral("Cannot undo the initial commit");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("reset")};
    switch (mode) {
    case UndoCommitMode::KeepStaged:
        args << QStringLiteral("--soft");
        break;
    case UndoCommitMode::KeepUnstaged:
        args << QStringLiteral("--mixed");
        break;
    case UndoCommitMode::Discard:
        args << QStringLiteral("--hard");
        break;
    }
    args << QStringLiteral("HEAD~1");

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git reset failed"), result);
    }
    return result;
}

QString GitService::headCommitMessage(const QString &repoPath) const
{
    m_lastError.clear();

    const GitProcessResult result = m_runner.run(
        repoPath, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%B"),
                   QStringLiteral("HEAD")});
    if (!result.success()) {
        setError(QStringLiteral("git log failed"), result);
        return {};
    }

    QString message = result.stdoutText;
    while (message.endsWith(QLatin1Char('\n'))) {
        message.chop(1);
    }
    return message;
}

CommitDetails GitService::commitDetails(const QString &repoPath, const QString &hash) const
{
    m_lastError.clear();
    CommitDetails details;

    QStringList showArgs;
    showArgs << QStringLiteral("show")
             << QStringLiteral("-s")
             << QStringLiteral("--format=%H%x09%P%x09%an%x09%ad%x09%s")
             << QStringLiteral("--date=iso-strict")
             << hash;

    const GitProcessResult showResult = m_runner.run(repoPath, showArgs);
    if (!showResult.success()) {
        setError(QStringLiteral("git show failed"), showResult);
        return details;
    }

    const std::vector<Commit> parsed = LogParser::parseLogOutput(showResult.stdoutText);
    if (!parsed.empty()) {
        details.commit = parsed.front();
    }

    const GitProcessResult diffResult =
        m_runner.run(repoPath, {QStringLiteral("diff-tree"), QStringLiteral("--root"),
                                QStringLiteral("--no-commit-id"), QStringLiteral("--name-status"),
                                QStringLiteral("-r"), QStringLiteral("-z"), hash});
    if (!diffResult.success()) {
        setError(QStringLiteral("git diff-tree failed"), diffResult);
        return details;
    }

    const QStringList fields = StatusParser::splitNulSeparated(diffResult.stdoutText);
    for (int i = 0; i < fields.size(); ++i) {
        const QString status = fields.at(i).trimmed();
        if (status.isEmpty() || i + 1 >= fields.size()) {
            continue;
        }

        CommitFileChange change;
        change.status = status;

        QString path = fields.at(++i);
        if (status.startsWith(QLatin1Char('R')) || status.startsWith(QLatin1Char('C'))) {
            if (i + 1 < fields.size()) {
                path = fields.at(++i); // the new path follows the original one
            }
        }
        change.path = path;
        details.files.push_back(std::move(change));
    }

    return details;
}

std::vector<WorkingTreeChange> GitService::workingTreeChanges(const QString &repoPath) const
{
    m_lastError.clear();
    std::vector<WorkingTreeChange> changes;

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                QStringLiteral("-z")});
    if (!result.success()) {
        setError(QStringLiteral("git status failed"), result);
        return changes;
    }

    return StatusParser::parsePorcelainZOutput(result.stdoutText);
}

WorkingTreeChange GitService::changeForPath(const QString &repoPath, const QString &path) const
{
    WorkingTreeChange change;
    const QString normalizedPath = gitPathInRepo(repoPath, path);
    if (normalizedPath.isEmpty()) {
        return change;
    }

    const GitProcessResult result = m_runner.run(
        repoPath, {QStringLiteral("status"), QStringLiteral("--porcelain"), QStringLiteral("-z"),
                   QStringLiteral("--"), normalizedPath});
    if (!result.success()) {
        return change;
    }

    const QString renamedFromSuffix = QStringLiteral(" -> ") + normalizedPath;
    for (const WorkingTreeChange &parsed : StatusParser::parsePorcelainZOutput(result.stdoutText)) {
        if (parsed.path == normalizedPath || parsed.path.endsWith(renamedFromSuffix)) {
            return parsed;
        }
    }

    return change;
}

bool GitService::hasCachedDiffForPath(const QString &repoPath, const QString &path) const
{
    const QString normalizedPath = StatusParser::normalizeGitPath(path);
    if (normalizedPath.isEmpty()) {
        return false;
    }

    const auto hasCachedDiff = [&](const QStringList &paths) {
        for (const QString &diffPath : paths) {
            const GitProcessResult result =
                m_runner.run(repoPath, {QStringLiteral("diff"), QStringLiteral("--cached"),
                                        QStringLiteral("--quiet"), QStringLiteral("--"), diffPath});
            if (result.exitCode == 1) {
                return true;
            }
        }
        return false;
    };

    if (hasCachedDiff(directStagedPaths(normalizedPath))) {
        return true;
    }
    return hasCachedDiff(stagedIndexCandidates(m_runner, repoPath, normalizedPath));
}

QStringList GitService::stagedPaths(const QString &repoPath) const
{
    m_lastError.clear();
    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("diff"), QStringLiteral("--cached"),
                                QStringLiteral("--name-only"), QStringLiteral("-z")});
    if (!result.success()) {
        setError(QStringLiteral("git diff --cached failed"), result);
        return {};
    }
    return StatusParser::splitNulSeparated(result.stdoutText);
}

QString GitService::runDiffCommand(const QString &repoPath, const QStringList &args) const
{
    m_lastDiffCommand = formatGitCommand(repoPath, args);

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.stdoutText.trimmed().isEmpty()) {
        return acceptDiffOutput(result.stdoutText);
    }
    if (!result.diffSucceeded()) {
        setError(QStringLiteral("git diff failed"), result);
    }
    return {};
}

QString GitService::stagedDiffForPath(const QString &repoPath, const QString &path) const
{
    const QString normalizedPath = StatusParser::normalizeGitPath(path);
    if (normalizedPath.isEmpty()) {
        return {};
    }

    QStringList diffPaths = directStagedPaths(normalizedPath);

    auto recordCommand = [&](const QStringList &args) {
        m_lastDiffCommand = formatGitCommand(repoPath, args);
    };

    auto tryCachedForPath = [&](const QString &diffPath) -> QString {
        QStringList args{QStringLiteral("diff"), QStringLiteral("--no-ext-diff"),
                         QStringLiteral("-U3"), QStringLiteral("--cached"),
                         QStringLiteral("--"), diffPath};
        recordCommand(args);
        const GitProcessResult result = m_runner.run(repoPath, args);
        if (result.diffSucceeded() && !result.stdoutText.trimmed().isEmpty()) {
            const QString patch = acceptDiffOutput(result.stdoutText);
            if (!patch.isEmpty()) {
                return patch;
            }
            if (m_lastDiffIsBinary) {
                return {};
            }
        }
        m_lastError.clear();
        return {};
    };

    auto tryCachedForAll = [&]() -> QString {
        for (const QString &diffPath : diffPaths) {
            const QString patch = tryCachedForPath(diffPath);
            if (!patch.isEmpty()) {
                return patch;
            }
            if (m_lastDiffIsBinary) {
                return {};
            }
        }
        return {};
    };

    QString patch = tryCachedForAll();
    if (!patch.isEmpty() || m_lastDiffIsBinary) {
        return patch;
    }

    const QStringList candidates = stagedIndexCandidates(m_runner, repoPath, normalizedPath);
    if (!candidates.isEmpty()) {
        diffPaths = uniquePaths(candidates + diffPaths);
        patch = tryCachedForAll();
        if (!patch.isEmpty() || m_lastDiffIsBinary) {
            return patch;
        }
    }

    const bool headExists =
        m_runner.run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                                QStringLiteral("HEAD")})
            .success();

    if (headExists) {
        for (const QString &diffPath : diffPaths) {
            QStringList args{QStringLiteral("diff"), QStringLiteral("-U3"),
                             QStringLiteral("HEAD:") + diffPath, QStringLiteral(":0:") + diffPath};
            recordCommand(args);
            const GitProcessResult colon = m_runner.run(repoPath, args);
            if (colon.diffSucceeded() && !colon.stdoutText.trimmed().isEmpty()) {
                const QString patch = acceptDiffOutput(colon.stdoutText);
                if (!patch.isEmpty()) {
                    return patch;
                }
                if (m_lastDiffIsBinary) {
                    return {};
                }
            }
            m_lastError.clear();
            if (m_lastDiffIsBinary) {
                return {};
            }
        }
    }

    QStringList fullArgs{QStringLiteral("diff"), QStringLiteral("--no-ext-diff"),
                         QStringLiteral("-U3"), QStringLiteral("--cached")};
    recordCommand(fullArgs);
    const GitProcessResult full = m_runner.run(repoPath, fullArgs);
    if (full.diffSucceeded() && !full.stdoutText.trimmed().isEmpty()) {
        const QString extracted = DiffParser::extractFilePatch(full.stdoutText, normalizedPath);
        if (!extracted.isEmpty()) {
            return acceptDiffOutput(extracted);
        }
        for (const QString &diffPath : diffPaths) {
            const QString byPath = DiffParser::extractFilePatch(full.stdoutText, diffPath);
            if (!byPath.isEmpty()) {
                return acceptDiffOutput(byPath);
            }
        }
    }

    return {};
}

QString GitService::workingTreeFileDiff(const QString &repoPath,
                                        const QString &path,
                                        WorkingDiffScope scope,
                                        const WorkingTreeChange &change) const
{
    m_lastError.clear();
    m_lastDiffCommand.clear();
    m_lastDiffIsBinary = false;

    const QString normalizedPath = gitPathInRepo(repoPath, path);
    if (normalizedPath.isEmpty()) {
        return {};
    }

    const QStringList diffPaths = pathsForDiff(normalizedPath);

    auto runDiff = [&](const QStringList &extraArgs, const QStringList &paths) -> QString {
        QStringList args{QStringLiteral("diff"), QStringLiteral("--no-ext-diff"),
                         QStringLiteral("--unified=3")};
        args << extraArgs;
        if (!paths.isEmpty()) {
            args << QStringLiteral("--") << paths;
        }
        return runDiffCommand(repoPath, args);
    };

    switch (scope) {
    case WorkingDiffScope::Staged:
        if (!hasCachedDiffForPath(repoPath, normalizedPath)) {
            return {};
        }
        return stagedDiffForPath(repoPath, normalizedPath);
    case WorkingDiffScope::AgainstHead:
        return runDiff({QStringLiteral("HEAD")}, diffPaths);
    case WorkingDiffScope::Unstaged:
        break;
    }

    if (change.isUntracked()) {
        const QString absPath = QDir(repoPath).filePath(diffPaths.front());
        if (isWorktreePathBinary(absPath)) {
            m_lastDiffIsBinary = true;
            return {};
        }

        m_lastDiffCommand.clear();
        QStringList args;
        args << QStringLiteral("diff") << QStringLiteral("--unified=3") << QStringLiteral("--no-index")
             << QStringLiteral("/dev/null") << absPath;

        const GitProcessResult result = m_runner.run(repoPath, args);
        if (!result.diffSucceeded()) {
            setError(QStringLiteral("git diff failed"), result);
            return {};
        }
        return acceptDiffOutput(result.stdoutText);
    }

    return runDiff({}, diffPaths);
}

QString GitService::commitFileDiff(const QString &repoPath,
                                   const QString &hash,
                                   const QString &path) const
{
    m_lastError.clear();
    m_lastDiffIsBinary = false;

    const QString gitPath = gitPathInRepo(repoPath, path);
    if (gitPath.isEmpty()) {
        return {};
    }

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("show"), QStringLiteral("--format="),
                                QStringLiteral("--unified=3"), hash, QStringLiteral("--"), gitPath});
    if (!result.success()) {
        setError(QStringLiteral("git show failed"), result);
        return {};
    }

    if (isBinaryDiffOutput(result.stdoutText)
        || result.stderrText.contains(QStringLiteral("Binary files"), Qt::CaseInsensitive)
        || result.stderrText.contains(QStringLiteral("binary file"), Qt::CaseInsensitive)) {
        m_lastDiffIsBinary = true;
        return {};
    }
    return result.stdoutText;
}

std::vector<Commit> GitService::logFileHistory(const QString &repoPath, const QString &path) const
{
    m_lastError.clear();

    const QString gitPath = gitPathInRepo(repoPath, path);
    if (gitPath.isEmpty()) {
        return {};
    }

    const GitProcessResult result = m_runner.run(
        repoPath,
        {QStringLiteral("log"), QStringLiteral("--follow"),
         QStringLiteral("--format=%H%x09%P%x09%an%x09%ad%x09%s"),
         QStringLiteral("--date=iso-strict"), QStringLiteral("--"), gitPath});
    if (!result.success()) {
        setError(QStringLiteral("git log failed"), result);
        return {};
    }

    return LogParser::parseLogOutput(result.stdoutText);
}

WorkingFileContent GitService::workingTreeFileContent(const QString &repoPath,
                                                      const QString &path,
                                                      WorkingDiffScope scope,
                                                      const WorkingTreeChange &change,
                                                      WorkingFileSide side) const
{
    m_lastError.clear();

    WorkingFileContent result;
    const QString normalizedPath = StatusParser::normalizeGitPath(path);
    if (normalizedPath.isEmpty()) {
        result.error = QStringLiteral("File path is empty");
        return result;
    }

    const QStringList diffPaths = pathsForDiff(normalizedPath);
    if (diffPaths.isEmpty()) {
        result.error = QStringLiteral("File path is empty");
        return result;
    }
    const QString gitPath = diffPaths.front();

    const auto headExists = [&]() {
        return m_runner
            .run(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
                            QStringLiteral("HEAD")})
            .success();
    };

    const auto readGitSpec = [&](const QString &spec) -> WorkingFileContent {
        WorkingFileContent blob;
        const GitProcessResult showResult =
            m_runner.run(repoPath, {QStringLiteral("show"), spec});
        if (showResult.stderrText.contains(QStringLiteral("Binary files"), Qt::CaseInsensitive)
            || showResult.stderrText.contains(QStringLiteral("binary file"), Qt::CaseInsensitive)) {
            blob.ok = true;
            blob.binary = true;
            return blob;
        }
        if (!showResult.success()) {
            if (showResult.stderrText.contains(QStringLiteral("exists on disk"),
                                               Qt::CaseInsensitive)
                || showResult.stderrText.contains(QStringLiteral("does not exist"),
                                                  Qt::CaseInsensitive)
                || showResult.stderrText.contains(QStringLiteral("bad revision"),
                                                  Qt::CaseInsensitive)) {
                blob.missing = true;
                return blob;
            }
            blob.error = showResult.stderrText.trimmed();
            if (blob.error.isEmpty()) {
                blob.error = QStringLiteral("git show failed");
            }
            return blob;
        }
        if (showResult.stdoutText.contains(QChar::Null)) {
            blob.ok = true;
            blob.binary = true;
            return blob;
        }
        blob.ok = true;
        blob.content = showResult.stdoutText;
        return blob;
    };

    const auto readWorktree = [&]() -> WorkingFileContent {
        WorkingFileContent file;
        const QString absPath = QDir(repoPath).filePath(gitPath);
        QFile io(absPath);
        if (!io.exists()) {
            file.missing = true;
            return file;
        }
        if (!io.open(QIODevice::ReadOnly)) {
            file.error = io.errorString();
            return file;
        }
        const QByteArray bytes = io.readAll();
        if (bytes.contains('\0')) {
            file.ok = true;
            file.binary = true;
            return file;
        }
        file.ok = true;
        file.content = QString::fromUtf8(bytes);
        return file;
    };

    switch (scope) {
    case WorkingDiffScope::Staged:
        if (side == WorkingFileSide::Before) {
            if (!headExists()) {
                result.missing = true;
                return result;
            }
            return readGitSpec(QStringLiteral("HEAD:") + gitPath);
        }
        return readGitSpec(QStringLiteral(":") + gitPath);

    case WorkingDiffScope::AgainstHead:
        if (side == WorkingFileSide::Before) {
            if (!headExists()) {
                result.missing = true;
                return result;
            }
            return readGitSpec(QStringLiteral("HEAD:") + gitPath);
        }
        return readWorktree();

    case WorkingDiffScope::Unstaged:
        if (change.isUntracked()) {
            if (side == WorkingFileSide::Before) {
                result.missing = true;
                return result;
            }
            return readWorktree();
        }
        if (side == WorkingFileSide::Before) {
            const WorkingFileContent index = readGitSpec(QStringLiteral(":") + gitPath);
            if (index.ok || index.binary || !index.error.isEmpty()) {
                return index;
            }
            if (!headExists()) {
                result.missing = true;
                return result;
            }
            return readGitSpec(QStringLiteral("HEAD:") + gitPath);
        }
        return readWorktree();
    }

    result.error = QStringLiteral("Unsupported scope");
    return result;
}

WorkingFileContent GitService::commitFileContent(const QString &repoPath,
                                                 const QString &hash,
                                                 const QString &path,
                                                 WorkingFileSide side) const
{
    m_lastError.clear();

    WorkingFileContent result;
    const QString normalizedPath = StatusParser::normalizeGitPath(path);
    if (normalizedPath.isEmpty() || hash.isEmpty()) {
        result.error = QStringLiteral("File path or commit is empty");
        return result;
    }

    const QString gitPath = pathsForDiff(normalizedPath).value(0);
    if (gitPath.isEmpty()) {
        result.error = QStringLiteral("File path is empty");
        return result;
    }

    const auto readGitSpec = [&](const QString &spec) -> WorkingFileContent {
        WorkingFileContent blob;
        const GitProcessResult showResult =
            m_runner.run(repoPath, {QStringLiteral("show"), spec});
        if (showResult.stderrText.contains(QStringLiteral("Binary files"), Qt::CaseInsensitive)
            || showResult.stderrText.contains(QStringLiteral("binary file"), Qt::CaseInsensitive)) {
            blob.ok = true;
            blob.binary = true;
            return blob;
        }
        if (!showResult.success()) {
            blob.missing = true;
            return blob;
        }
        if (showResult.stdoutText.contains(QChar::Null)) {
            blob.ok = true;
            blob.binary = true;
            return blob;
        }
        blob.ok = true;
        blob.content = showResult.stdoutText;
        return blob;
    };

    if (side == WorkingFileSide::After) {
        return readGitSpec(hash + QLatin1Char(':') + gitPath);
    }

    const GitProcessResult parentResult =
        m_runner.run(repoPath, {QStringLiteral("rev-parse"), hash + QStringLiteral("^")});
    if (!parentResult.success()) {
        result.missing = true;
        return result;
    }

    const QString parentHash = parentResult.stdoutText.trimmed();
    if (parentHash.isEmpty()) {
        result.missing = true;
        return result;
    }

    return readGitSpec(parentHash + QLatin1Char(':') + gitPath);
}

GitProcessResult GitService::mergeAbort(const QString &repoPath) const
{
    m_lastError.clear();
    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("merge"), QStringLiteral("--abort")});
    if (!result.success()) {
        setError(QStringLiteral("git merge --abort failed"), result);
    }
    return result;
}

QStringList GitService::unmergedFiles(const QString &repoPath) const
{
    const GitProcessResult result = m_runner.run(
        repoPath, {QStringLiteral("diff"), QStringLiteral("--name-only"),
                   QStringLiteral("--diff-filter=U"), QStringLiteral("-z")});
    if (!result.success()) {
        return {};
    }
    return StatusParser::splitNulSeparated(result.stdoutText);
}

std::vector<StashEntry> GitService::stashes(const QString &repoPath) const
{
    m_lastError.clear();
    std::vector<StashEntry> list;

    const GitProcessResult result =
        m_runner.run(repoPath, {QStringLiteral("stash"), QStringLiteral("list"),
                                QStringLiteral("--format=%gd%x09%s")});
    if (!result.success()) {
        setError(QStringLiteral("git stash list failed"), result);
        return list;
    }

    for (const QString &line :
         result.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const int tab = line.indexOf(QLatin1Char('\t'));
        if (tab <= 0) {
            continue;
        }

        StashEntry entry;
        entry.ref = line.left(tab).trimmed();
        entry.description = line.mid(tab + 1);
        // "stash@{2}" -> 2
        const int open = entry.ref.indexOf(QLatin1Char('{'));
        const int close = entry.ref.indexOf(QLatin1Char('}'));
        bool ok = false;
        if (open >= 0 && close > open) {
            entry.index = entry.ref.mid(open + 1, close - open - 1).toInt(&ok);
        }
        if (!ok) {
            continue;
        }
        list.push_back(std::move(entry));
    }

    return list;
}

GitProcessResult GitService::stashSave(const QString &repoPath, const QString &message,
                                       bool includeUntracked) const
{
    m_lastError.clear();

    if (!hasUncommittedChanges(repoPath)) {
        m_lastError = QStringLiteral("There are no changes to stash");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    QStringList args{QStringLiteral("stash"), QStringLiteral("push")};
    if (includeUntracked) {
        args << QStringLiteral("--include-untracked");
    }
    const QString trimmed = message.trimmed();
    if (!trimmed.isEmpty()) {
        args << QStringLiteral("-m") << trimmed;
    }

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git stash push failed"), result);
    }
    return result;
}

GitProcessResult GitService::stashApply(const QString &repoPath, int index) const
{
    m_lastError.clear();
    if (index < 0) {
        m_lastError = QStringLiteral("Invalid stash index");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result = m_runner.run(
        repoPath, {QStringLiteral("stash"), QStringLiteral("apply"),
                   QStringLiteral("stash@{%1}").arg(index)});
    if (!result.success()) {
        setError(QStringLiteral("git stash apply failed"), result);
    }
    return result;
}

GitProcessResult GitService::stashPop(const QString &repoPath, int index) const
{
    m_lastError.clear();
    if (index < 0) {
        m_lastError = QStringLiteral("Invalid stash index");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result = m_runner.run(
        repoPath, {QStringLiteral("stash"), QStringLiteral("pop"),
                   QStringLiteral("stash@{%1}").arg(index)});
    if (!result.success()) {
        setError(QStringLiteral("git stash pop failed"), result);
    }
    return result;
}

GitProcessResult GitService::stashDrop(const QString &repoPath, int index) const
{
    m_lastError.clear();
    if (index < 0) {
        m_lastError = QStringLiteral("Invalid stash index");
        GitProcessResult result;
        result.exitCode = 1;
        return result;
    }

    const GitProcessResult result = m_runner.run(
        repoPath, {QStringLiteral("stash"), QStringLiteral("drop"),
                   QStringLiteral("stash@{%1}").arg(index)});
    if (!result.success()) {
        setError(QStringLiteral("git stash drop failed"), result);
    }
    return result;
}

GitProcessResult GitService::merge(const QString &repoPath,
                                   const QString &branch,
                                   bool noFf) const
{
    m_lastError.clear();

    QStringList args{QStringLiteral("merge"), branch};
    if (noFf) {
        args << QStringLiteral("--no-ff");
    }

    const GitProcessResult result = m_runner.run(repoPath, args);
    if (!result.success()) {
        setError(QStringLiteral("git merge failed"), result);
    }
    return result;
}

void GitService::setError(const QString &message, const GitProcessResult &result) const
{
    m_lastError = message;
    const QString detail = result.stderrText.trimmed();
    if (!detail.isEmpty()) {
        m_lastError += QStringLiteral(": ") + detail;
    }
}
