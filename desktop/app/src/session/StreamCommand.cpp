// SPDX-License-Identifier: GPL-3.0-only
#include "StreamCommand.h"
#include "../../../runtime/stream/AuroraStreamSessionProtocol.h"
#include "../../../runtime/stream/AuroraStreamStartup.h"
#include "aurora_session.h"
#include "../../../runtime/stream/session-control/SessionControlCodec.h"
#include "ClientProof.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>

#include <utility>

namespace Aurora::Stream {
namespace {

const auto embeddedKey = QStringLiteral("AURORA_EMBEDDED_SESSION");
const auto deviceNameKey = QStringLiteral("AURORA_STREAM_DEVICE_NAME");
const auto preferencesKey = QStringLiteral("AURORA_STREAM_PREFERENCES");
const auto detailsKey = QStringLiteral("AURORA_CONNECTION_DETAILS");
const auto relayBaseKey = QStringLiteral("AURORA_GAMESTREAM_RELAY_BASE");
const auto relayHostKey = QStringLiteral("AURORA_GAMESTREAM_HOST_UUID");
const auto pairedHostKey = QStringLiteral("AURORA_GAMESTREAM_PAIRED_HOST_UUID");
const auto hostCertificateKey = QStringLiteral("AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256");
const auto resumeOnlyKey = QStringLiteral("AURORA_STREAM_RESUME_ONLY");
const auto safetySessionKey = QStringLiteral("AURORA_STREAM_SAFETY_SESSION");
const auto appearanceBinaryKey = QStringLiteral("AURORA_PRIVACY_APPEARANCE_BINARY");
const auto runtimeFlag = QStringLiteral("--aurora-runtime");

bool absoluteFilesystemPath(const QString &path)
{
    if (path.contains(QChar::Null))
        return false;
#ifdef Q_OS_WIN
    static const QRegularExpression root(QStringLiteral(R"(\A(?:[A-Za-z]:/|//[^/]+/[^/]+(?:/|\z)))"));
    return root.match(QDir::fromNativeSeparators(path)).hasMatch();
#else
    return path.startsWith(QLatin1Char('/'));
#endif
}

QString existingProgram(const QString &directory, const QString &relativePath)
{
    if (!absoluteFilesystemPath(directory))
        return {};
    const auto file = QDir(directory).filePath(relativePath);
    return QFileInfo(file).isFile() ? file : QString();
}

QString windowsInstallRoot(const QString &directory)
{
    QDir root(QDir::cleanPath(QDir::fromNativeSeparators(directory)));
    if ((root.dirName().compare(QStringLiteral("Stream"), Qt::CaseInsensitive) == 0
         || root.dirName().compare(QStringLiteral("Moonlight"), Qt::CaseInsensitive) == 0)
        && root.cdUp()
        && root.dirName().compare(QStringLiteral("Components"), Qt::CaseInsensitive) == 0
        && root.cdUp()) {
        return root.path();
    }
    return directory;
}

QString endpointArgument(const Route &route)
{
    const auto family = route.address.protocol();
    if (route.port <= 0 || route.port > 65535 || !route.address.scopeId().isEmpty()
        || route.address.isMulticast() || route.address.isBroadcast()) {
        return {};
    }
    if (family == QAbstractSocket::IPv4Protocol && route.address != QHostAddress::AnyIPv4)
        return QStringLiteral("%1:%2").arg(route.address.toString()).arg(route.port);
    if (family == QAbstractSocket::IPv6Protocol && route.address != QHostAddress::AnyIPv6)
        return QStringLiteral("[%1]:%2").arg(route.address.toString()).arg(route.port);
    return {};
}

bool validHostId(const QString &id)
{
    return !id.trimmed().isEmpty() && id.size() <= 128 && !id.contains(QChar::Null);
}

Command baseCommand(const QString &program, QProcessEnvironment environment)
{
    for (const auto &key : {embeddedKey, deviceNameKey, preferencesKey, detailsKey, relayBaseKey, relayHostKey, pairedHostKey, hostCertificateKey, resumeOnlyKey, safetySessionKey, appearanceBinaryKey})
        environment.remove(key);
    environment.remove(StreamSession::SasAllowed);
    environment.remove(QString::fromLatin1(OptionsKey));
    return {program, QFileInfo(program).absolutePath(), {}, std::move(environment), true};
}

bool validSessionId(const QString &session)
{
    const auto bytes = session.toLatin1();
    return aurora_valid_session_hex32(bytes.constData(), bytes.size());
}

QStringList operationArguments(const Request &request, const QString &endpoint)
{
    switch (request.operation) {
    case Operation::Stream:
        return {QStringLiteral("stream"), endpoint, QStringLiteral("Desktop")};
    case Operation::Pair:
        return {QStringLiteral("pair"), endpoint};
    case Operation::BackgroundPair: {
        static const QRegularExpression id(QStringLiteral(R"(\A[0-9a-f]{32}\z)"));
        static const QRegularExpression pin(QStringLiteral(R"(\A[0-9]{4}\z)"));
        if (!id.match(request.pairingId).hasMatch() || !pin.match(request.pin).hasMatch())
            return {};
        return {QStringLiteral("pair"), QStringLiteral("--aurora-background"),
                QStringLiteral("--aurora-pair-id"), request.pairingId, QStringLiteral("--pin"), request.pin, endpoint};
    }
    case Operation::List:
        return {QStringLiteral("list"), endpoint};
    case Operation::Wallpaper: {
        static const QRegularExpression revision(QStringLiteral(R"(\A[A-F0-9]{64}\z)"));
        if (!validHostId(request.route.hostId)
            || (!request.wallpaperRevision.isEmpty() && !revision.match(request.wallpaperRevision).hasMatch())) {
            return {};
        }
        return {QStringLiteral("wallpaper"), endpoint, request.route.hostId,
                request.wallpaperRevision.isEmpty() ? QStringLiteral("-") : request.wallpaperRevision};
    }
    case Operation::Restart:
    case Operation::Shutdown:
    case Operation::PrivacyStatus:
    case Operation::PrivacyOn:
    case Operation::PrivacyOff:
    case Operation::PrivacyDisplayOff:
    case Operation::AppearanceRead:
    case Operation::AppearanceSave:
    case Operation::AppearanceReset:
    case Operation::BitrateStatus:
    case Operation::BitrateSet:
    case Operation::DisplayControl:
    case Operation::RouteProbe:
    case Operation::SessionSafety:
        break;
    }

    static const QRegularExpression uuid(QStringLiteral(R"(\A[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}\z)"));
    if (!uuid.match(request.route.hostId).hasMatch() || request.route.port <= 5)
        return {};
    const auto &id = request.route.hostId;
    switch (request.operation) {
    case Operation::SessionSafety: {
        const auto action = Control::safetyArgument(request.safetyAction, request.audioGain);
        if (request.route.certificateSha256.size() != 32 || !validSessionId(request.safetySessionId) || action.isEmpty())
            return {};
        return {QStringLiteral("session-safety"), endpoint, id, request.safetySessionId, action};
    }
    case Operation::RouteProbe:
        return request.route.certificateSha256.size() == 32
            ? QStringList{QStringLiteral("route-probe"), endpoint, id, QStringLiteral("sample")} : QStringList{};
    case Operation::Restart: return {QStringLiteral("power"), endpoint, id, QStringLiteral("restart")};
    case Operation::Shutdown: return {QStringLiteral("power"), endpoint, id, QStringLiteral("shutdown")};
    case Operation::PrivacyStatus: return {QStringLiteral("privacy"), endpoint, id, QString::fromLatin1(aurora_privacy_action(AURORA_PRIVACY_STATUS))};
    case Operation::PrivacyOn: return {QStringLiteral("privacy"), endpoint, id, QString::fromLatin1(aurora_privacy_action(AURORA_PRIVACY_ON))};
    case Operation::PrivacyOff: return {QStringLiteral("privacy"), endpoint, id, QString::fromLatin1(aurora_privacy_action(AURORA_PRIVACY_OFF))};
    case Operation::PrivacyDisplayOff: return {QStringLiteral("privacy"), endpoint, id, QString::fromLatin1(aurora_privacy_action(AURORA_PRIVACY_DISPLAY_OFF))};
    case Operation::AppearanceRead:
        return {QStringLiteral("privacy-appearance"), endpoint, id, QStringLiteral("read")};
    case Operation::AppearanceReset:
        return {QStringLiteral("privacy-appearance"), endpoint, id, QString::fromLatin1(aurora_privacy_appearance_action(true))};
    case Operation::AppearanceSave: {
        static const QRegularExpression preset(QStringLiteral(R"(\Aaurora-preset:[1-8]\z)"));
        if (!preset.match(request.appearanceFile).hasMatch() &&
            (!absoluteFilesystemPath(request.appearanceFile) || !QFileInfo(request.appearanceFile).isFile()))
            return {};
        return {QStringLiteral("privacy-appearance"), endpoint, id, QString::fromLatin1(aurora_privacy_appearance_action(false)), request.appearanceFile};
    }
    case Operation::DisplayControl: {
        const auto display = Control::displayArguments(request.display);
        if (!display) return {};
        QStringList args{QStringLiteral("display-control"), endpoint, id, request.display.operation};
        if (!display->id.isEmpty()) args.append(display->id);
        args.append(display->format);
        return args;
    }
    case Operation::BitrateStatus: return {QStringLiteral("bitrate"), endpoint, id, QStringLiteral("status")};
    case Operation::BitrateSet: {
        if (!request.bitrate || !validBitrateSession(request.bitrate->session) ||
            request.bitrate->kbps < AURORA_BITRATE_MIN_KBPS || request.bitrate->kbps > AURORA_BITRATE_MAX_KBPS)
            return {};
        return {QStringLiteral("bitrate"), endpoint, id, QStringLiteral("set"), request.bitrate->session,
                QString::number(request.bitrate->kbps), QString::number(request.bitrate->revision)};
    }
    default: return {};
    }
}

bool validInvitation(const QString &invitation)
{
    static const QRegularExpression pattern(QStringLiteral(R"(\A(-?[0-9]+):([0-9]+):[0-9a-f]{32}\z)"));
    const auto match = pattern.match(invitation);
    return match.hasMatch() && match.captured(1).toLongLong() != 0 && match.captured(2).toUInt() != 0;
}

CommandResult failure(CommandError error)
{
    return {std::nullopt, error};
}

} // namespace

QStringList pairedSasArguments(const Request &request)
{
    if (request.operation != Operation::SessionSafety || request.safetyAction != SessionSafetyAction::Sas)
        return {};
    const auto endpoint = endpointArgument(request.route);
    if (endpoint.isEmpty()) return {};
    return operationArguments(request, endpoint);
}

bool validBitrateSession(const QString &session)
{
    return validSessionId(session);
}

std::optional<RouteQuality> parseRouteQuality(const QByteArray &response)
{
    const auto bytes = response.trimmed();
    RouteQuality quality{};
    if (!aurora_route_parse(bytes.constData(), bytes.size(), &quality)) return std::nullopt;
    return quality;
}

bool betterRouteQuality(RouteQuality current, RouteQuality candidate)
{
    return aurora_route_better(current, candidate);
}

RuntimePlatform currentPlatform()
{
#ifdef Q_OS_WIN
    return RuntimePlatform::Windows;
#elif defined(Q_OS_MACOS)
    return RuntimePlatform::MacOS;
#else
    return RuntimePlatform::Unsupported;
#endif
}

bool isBundledStreamRuntime(const QString &program)
{
    return QFileInfo(program).completeBaseName() == QStringLiteral("AuroraStream");
}

QString findStreamRuntime(const QString &applicationDirectory, const RuntimeSearch &search)
{
    if (search.platform == RuntimePlatform::MacOS) {
        const auto integrated = existingProgram(applicationDirectory, QStringLiteral("AuroraStream"));
        if (!integrated.isEmpty())
            return integrated;
        auto roots = search.macApplicationDirectories;
        if (roots.isEmpty())
            roots = QStringList{QStringLiteral("/Applications"), QDir::home().filePath(QStringLiteral("Applications"))};
        for (const auto &root : roots) {
            const auto bundle = QDir(root).filePath(QStringLiteral("Moonlight.app"));
            if (absoluteFilesystemPath(root) && QFileInfo(bundle).isDir())
                return existingProgram(bundle, QStringLiteral("Contents/MacOS/Moonlight"));
        }
        return {};
    }

    if (search.platform != RuntimePlatform::Windows)
        return {};
    const auto root = windowsInstallRoot(applicationDirectory);
    for (const auto &relativePath : {QStringLiteral("Components/Stream/AuroraStream.exe"),
                                     QStringLiteral("Components/Moonlight/AuroraStream.exe"),
                                     QStringLiteral("Streamer/AuroraStream.exe"),
                                     QStringLiteral("Moonlight/Moonlight.exe")}) {
        const auto program = existingProgram(root, relativePath);
        if (!program.isEmpty())
            return program;
    }
    for (const auto &key : {QStringLiteral("ProgramW6432"), QStringLiteral("ProgramFiles"),
                            QStringLiteral("ProgramFiles(x86)")}) {
        const auto program = existingProgram(search.environment.value(key),
                                             QStringLiteral("Moonlight Game Streaming/Moonlight.exe"));
        if (!program.isEmpty())
            return program;
    }
    for (auto path : search.environment.value(QStringLiteral("PATH")).split(QLatin1Char(';'))) {
        path = path.trimmed();
        if (path.size() >= 2 && path.startsWith(QLatin1Char('"')) && path.endsWith(QLatin1Char('"')))
            path = path.mid(1, path.size() - 2);
        const auto program = existingProgram(path, QStringLiteral("Moonlight.exe"));
        if (!program.isEmpty())
            return program;
    }
    return {};
}

Command macStartupCommand(const QString &program, const QString &deviceName)
{
    auto cmd = baseCommand(program, QProcessEnvironment::systemEnvironment());
    cmd.environment.remove(StreamSession::SwitchChannel);
    cmd.environment.remove(StreamSession::DisplayChannel);
    if (!cmd.environment.contains("AURORA_QT_SESSION"))
        cmd.environment.insert("AURORA_QT_SESSION", "1");
    cmd.environment.insert(deviceNameKey, deviceName);
    cmd.environment.insert(detailsKey, "1");
    cmd.arguments = QStringList{runtimeFlag, QStringLiteral("stream"), QString::fromLatin1(AwaitLaunch)};
    return cmd;
}

CommandResult makeCommand(const QString &program, const Request &request, RuntimePlatform platform,
                          const QProcessEnvironment &environment)
{
    if (platform == RuntimePlatform::Unsupported)
        return failure(CommandError::UnsupportedPlatform);
    if (request.operation == Operation::SessionSafety && request.safetyAction == SessionSafetyAction::Sas)
        return failure(CommandError::InvalidArguments);
    if (!absoluteFilesystemPath(program) || QFileInfo(program).fileName().isEmpty())
        return failure(CommandError::InvalidProgram);

    const auto endpoint = endpointArgument(request.route);
    if (endpoint.isEmpty())
        return failure(CommandError::InvalidEndpoint);

    const bool bundled = isBundledStreamRuntime(program);
    const bool playback = request.operation == Operation::Stream;
    const bool upstreamCommand = playback || request.operation == Operation::Pair || request.operation == Operation::List;
    if (!bundled && (!upstreamCommand || request.route.viaEmbeddedTailnet))
        return failure(CommandError::BundledRuntimeRequired);

    auto command = baseCommand(program, environment);
    if (!request.route.certificateSha256.isEmpty()) {
        if (!bundled || request.route.certificateSha256.size() != 32 || !validHostId(request.route.hostId))
            return failure(CommandError::InvalidArguments);
        command.environment.insert(hostCertificateKey, QString::fromLatin1(request.route.certificateSha256.toHex()));
    }
    if (request.route.viaEmbeddedTailnet) {
        // The worker reserves base - 5 through base + 21. Match AuroraStreamEntry.h.
        if (request.route.address.protocol() != QAbstractSocket::IPv4Protocol
            || request.route.address != QHostAddress::LocalHost
            || request.route.port <= 5 || request.route.port > 65535 - 21
            || !validHostId(request.route.hostId)) {
            return failure(CommandError::InvalidRelay);
        }
        command.environment.insert(relayBaseKey, QString::number(request.route.port));
        command.environment.insert(relayHostKey, request.route.hostId);
    }

    if (bundled && (playback || request.operation == Operation::List) && validHostId(request.route.hostId))
        command.environment.insert(pairedHostKey, request.route.hostId);

    command.arguments = operationArguments(request, endpoint);
    if (command.arguments.isEmpty())
        return failure(CommandError::InvalidArguments);
    if (bundled)
        command.arguments.prepend(runtimeFlag);
    if (request.operation == Operation::AppearanceRead)
        command.environment.insert(appearanceBinaryKey, QStringLiteral("1"));

    if (playback) {
        if (!request.safetySessionId.isEmpty()) {
            if (!bundled || !validSessionId(request.safetySessionId))
                return failure(CommandError::InvalidArguments);
            command.environment.insert(safetySessionKey, request.safetySessionId);
            if (request.allowSas && request.route.certificateSha256.size() == 32)
                command.environment.insert(StreamSession::SasAllowed, QStringLiteral("1"));
        }
        if (request.resumeOnly) {
            if (!bundled || request.route.certificateSha256.size() != 32)
                return failure(CommandError::InvalidArguments);
            command.environment.insert(resumeOnlyKey, QStringLiteral("1"));
        }
        const bool embedded = !request.embeddedInvitation.isEmpty();
        if (embedded && (platform != RuntimePlatform::Windows || !bundled || !validInvitation(request.embeddedInvitation)))
            return failure(CommandError::InvalidArguments);
        if (embedded)
            command.environment.insert(embeddedKey, request.embeddedInvitation);

        if (!validLaunchOptions(request.launchOptions))
            return failure(CommandError::InvalidArguments);
        if (bundled)
            command.environment.insert(QString::fromLatin1(OptionsKey),
                QString::fromUtf8(QJsonDocument(request.launchOptions).toJson(QJsonDocument::Compact)));
        else
            command.arguments.append(engineArguments(request.launchOptions, false, false));

        command.captureOutput = request.readConnectionDetails || platform == RuntimePlatform::MacOS;
        if (request.readConnectionDetails)
            command.environment.insert(detailsKey, QStringLiteral("1"));
        const bool namedMacSession = platform == RuntimePlatform::MacOS && !request.deviceName.trimmed().isEmpty();
        if (namedMacSession) {
            if (request.deviceName.contains(QChar::Null))
                return failure(CommandError::InvalidArguments);
            command.environment.insert(deviceNameKey, request.deviceName);
        }
        if (namedMacSession || (bundled && !request.sessionPreferences.isEmpty())) {
            command.environment.insert(preferencesKey,
                QString::fromUtf8(QJsonDocument(request.sessionPreferences).toJson(QJsonDocument::Compact)));
        }
    } else if (request.operation == Operation::Pair) {
        command.captureOutput = false;
    }
    return {std::move(command), CommandError::None};
}

CommandResult makeClientProofCommand(const QString &program, const QByteArray &challenge,
    const QByteArray &hostFingerprint, RuntimePlatform platform, const QProcessEnvironment &environment)
{
    if (platform == RuntimePlatform::Unsupported)
        return failure(CommandError::UnsupportedPlatform);
    if (!isBundledStreamRuntime(program) || !absoluteFilesystemPath(program))
        return failure(CommandError::BundledRuntimeRequired);
    if (challenge.size() != ClientProof::ChallengeSize || hostFingerprint.size() != ClientProof::DigestSize ||
        challenge.mid(ClientProof::DigestSize, ClientProof::DigestSize) != hostFingerprint)
        return failure(CommandError::InvalidArguments);

    auto command = baseCommand(program, environment);
    command.environment.insert(hostCertificateKey, QString::fromLatin1(hostFingerprint.toHex()));
    command.arguments = QStringList{runtimeFlag, QStringLiteral("client-proof"), QString::fromLatin1(challenge.toHex())};
    return {std::move(command), CommandError::None};
}

std::optional<ClientProofResult> parseClientProofOutput(const QByteArray &output)
{
    if (output.size() > MaxClientProofOutputBytes)
        return {};
    const auto fields = output.trimmed().split(',');
    if (fields.size() != 3 || fields.at(0) != ClientProof::Domain)
        return {};
    ClientProofResult proof{QByteArray::fromBase64(fields.at(1)), QByteArray::fromBase64(fields.at(2))};
    if (proof.certificate.isEmpty() || proof.certificate.size() > ClientProof::MaxCertificateBytes ||
        proof.signature.isEmpty() || proof.signature.size() > ClientProof::MaxSignatureBytes ||
        proof.certificate.toBase64() != fields.at(1) || proof.signature.toBase64() != fields.at(2))
        return {};
    return proof;
}

CommandResult makeProbeCommand(const QString &program, Probe probe, RuntimePlatform platform,
                               const QProcessEnvironment &environment)
{
    if (platform == RuntimePlatform::Unsupported || (probe == Probe::EmbeddedWindow && platform != RuntimePlatform::Windows))
        return failure(CommandError::UnsupportedPlatform);
    if (!absoluteFilesystemPath(program))
        return failure(CommandError::InvalidProgram);
    if (!isBundledStreamRuntime(program))
        return failure(CommandError::BundledRuntimeRequired);

    auto command = baseCommand(program, environment);
    switch (probe) {
    case Probe::HostIdentity: command.arguments = QStringList{QStringLiteral("--aurora-host-identity-info")}; break;
    case Probe::Runtime: command.arguments = QStringList{QStringLiteral("--aurora-runtime-info")}; break;
    case Probe::EmbeddedWindow: command.arguments = QStringList{QStringLiteral("--aurora-embedded-info")}; break;
    case Probe::GameStreamRelay: command.arguments = QStringList{QStringLiteral("--aurora-gamestream-relay-info")}; break;
    case Probe::BackgroundPair:
        command.arguments = QStringList{runtimeFlag, QStringLiteral("pair"), QStringLiteral("--aurora-background"),
                                        QStringLiteral("--help")};
        break;
    default: return failure(CommandError::InvalidArguments);
    }
    return {std::move(command), CommandError::None};
}

bool probeSucceeded(Probe probe, int exitCode, const QByteArray &output)
{
    if (exitCode != 0)
        return false;
    switch (probe) {
    case Probe::HostIdentity: return output.trimmed() == "aurora-host-identity/1";
    case Probe::Runtime: return output.trimmed() == "aurora-stream/1";
    case Probe::EmbeddedWindow: return output.trimmed() == "aurora-embedded/1";
    case Probe::GameStreamRelay: return output.trimmed() == "aurora-gamestream-relay/1";
    case Probe::BackgroundPair: return output.contains("--aurora-background") && output.contains("--aurora-pair-id");
    }
    return false;
}

} // namespace Aurora::Stream
