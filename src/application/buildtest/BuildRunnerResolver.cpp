#include "BuildRunnerResolver.h"

#include "../../domain/errors/AppError.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUuid>

#include <utility>

namespace devhub::application::buildtest::detail {
namespace {

shared::common::Result<CommandInvocation> failure(const QString& message, const QString& details, const QString& operation)
{
    return shared::common::Result<CommandInvocation>::failure(domain::errors::AppError::failure(
        domain::errors::ErrorCode::InvalidArgument, domain::errors::ErrorCategory::Process,
        message, details, operation));
}

QString resolvedExecutable(const QString& candidate)
{
    const QString trimmed = candidate.trimmed();
    if (trimmed.isEmpty()) return {};
    QFileInfo info(trimmed);
    if (info.isAbsolute() || trimmed.contains(QLatin1Char('/')) || trimmed.contains(QLatin1Char('\\')))
        return info.isFile() ? info.canonicalFilePath() : QString{};
    return QStandardPaths::findExecutable(trimmed);
}

bool safeMakeTarget(const QString& target)
{
    static const QRegularExpression pattern(QStringLiteral(R"(^[A-Za-z0-9_./:-]{1,200}$)"));
    return pattern.match(target).hasMatch() && !target.startsWith(QLatin1Char('-'))
        && !target.contains(QStringLiteral(".."));
}

} // namespace

shared::common::Result<CommandInvocation> resolveRunner(const BuildProfile& profile,
    const QString& root, QString workingDirectory, bool rebuild, const QString& logDirectory,
    const WorkspacePathValidator& pathWithinWorkspace)
{
CommandInvocation invocation;
    invocation.workingDirectory = std::move(workingDirectory);
    const auto requireBuildDirectory = [&]() -> bool {
        QString directory;
        if (!pathWithinWorkspace(profile.buildDirectory, root, true, &directory) || !QFileInfo(directory).isDir()) return false;
        invocation.workingDirectory = root;
        return true;
    };
    QString tool;
    switch (profile.runner) {
    case RunnerType::CMakeConfigure:
        tool = resolvedExecutable(QStringLiteral("cmake"));
        if (tool.isEmpty()) return failure(BuildExecutionCoordinator::tr("CMake is not installed or could not be found on PATH."), {}, QStringLiteral("resolve CMake"));
        invocation.executable = tool;
        if (!profile.preset.isEmpty()) {
            QString directory;
            if (profile.buildDirectory.isEmpty() || !pathWithinWorkspace(profile.buildDirectory, root, false, &directory))
                return failure(BuildExecutionCoordinator::tr("The configure preset's build directory could not be verified inside the workspace."),
                    profile.buildDirectory, QStringLiteral("validate CMake configure preset directory"));
            invocation.arguments = {QStringLiteral("--preset"), profile.preset};
        }
        else {
            QString directory;
            if (profile.buildDirectory.isEmpty() || !pathWithinWorkspace(profile.buildDirectory, root, false, &directory))
                return failure(BuildExecutionCoordinator::tr("The configured build directory is outside the workspace."), profile.buildDirectory,
                                                   QStringLiteral("validate CMake build directory"));
            invocation.arguments = {QStringLiteral("-S"), root, QStringLiteral("-B"), directory};
        }
        invocation.workingDirectory = root;
        invocation.stage = BuildExecutionCoordinator::tr("Configure");
        break;
    case RunnerType::CMakeBuild: {
        tool = resolvedExecutable(QStringLiteral("cmake"));
        if (tool.isEmpty()) return failure(BuildExecutionCoordinator::tr("CMake is not installed or could not be found on PATH."), {}, QStringLiteral("resolve CMake"));
        invocation.executable = tool;
        if (!profile.preset.isEmpty()) {
            QString directory;
            if (profile.buildDirectory.isEmpty() || !pathWithinWorkspace(profile.buildDirectory, root, true, &directory)
                || !QFileInfo(directory).isDir())
                return failure(BuildExecutionCoordinator::tr("The build preset's configured build directory is missing or outside the workspace."),
                    profile.buildDirectory, QStringLiteral("validate CMake build preset directory"));
            invocation.arguments = {QStringLiteral("--build"), QStringLiteral("--preset"), profile.preset};
            if (rebuild) invocation.arguments.append(QStringLiteral("--clean-first"));
        } else {
            if (!requireBuildDirectory()) return failure(BuildExecutionCoordinator::tr("Configure the CMake project before building."),
                profile.buildDirectory, QStringLiteral("validate CMake build tree"));
            invocation.arguments = {QStringLiteral("--build"), profile.buildDirectory};
            if (!profile.configuration.isEmpty()) invocation.arguments << QStringLiteral("--config") << profile.configuration;
            if (rebuild) invocation.arguments.append(QStringLiteral("--clean-first"));
        }
        invocation.stage = rebuild ? BuildExecutionCoordinator::tr("Rebuild") : BuildExecutionCoordinator::tr("Build");
        break;
    }
    case RunnerType::CTest: {
        tool = resolvedExecutable(QStringLiteral("ctest"));
        if (tool.isEmpty()) return failure(BuildExecutionCoordinator::tr("CTest is not installed or could not be found on PATH."), {}, QStringLiteral("resolve CTest"));
        if (profile.preset.isEmpty()) {
            if (!requireBuildDirectory()) return failure(BuildExecutionCoordinator::tr("Configure and build the CMake project before running CTest."),
                profile.buildDirectory, QStringLiteral("validate CTest build tree"));
        } else {
            QString directory;
            if (profile.buildDirectory.isEmpty() || !pathWithinWorkspace(profile.buildDirectory, root, true, &directory)
                || !QFileInfo(directory).isDir())
                return failure(BuildExecutionCoordinator::tr("The test preset's configured build directory is missing or outside the workspace."),
                    profile.buildDirectory, QStringLiteral("validate CTest preset directory"));
        }
        invocation.executable = tool;
        if (!profile.preset.isEmpty()) invocation.arguments = {QStringLiteral("--preset"), profile.preset};
        else {
            invocation.arguments = {QStringLiteral("--test-dir"), profile.buildDirectory};
            if (!profile.configuration.isEmpty()) invocation.arguments << QStringLiteral("-C") << profile.configuration;
        }
        invocation.arguments.append(QStringLiteral("--output-on-failure"));
        if (!profile.testFilter.trimmed().isEmpty()) invocation.arguments << QStringLiteral("-R") << profile.testFilter.trimmed();
        invocation.reportPath = QDir(logDirectory).filePath(QStringLiteral("buildtest-reports/%1.xml").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        invocation.arguments << QStringLiteral("--output-junit") << invocation.reportPath;
        invocation.stage = BuildExecutionCoordinator::tr("CTest");
        break;
    }
    case RunnerType::GoBuild:
    case RunnerType::GoTest:
        tool = resolvedExecutable(QStringLiteral("go"));
        if (tool.isEmpty()) return failure(BuildExecutionCoordinator::tr("Go is not installed or could not be found on PATH."), {}, QStringLiteral("resolve Go"));
        invocation.executable = tool;
        if (profile.runner == RunnerType::GoBuild) invocation.arguments = {QStringLiteral("build")};
        else {
            invocation.arguments = {QStringLiteral("test"), QStringLiteral("-json")};
            if (!profile.testFilter.trimmed().isEmpty())
                invocation.arguments << QStringLiteral("-run") << profile.testFilter.trimmed();
        }
        if (profile.arguments.isEmpty()) invocation.arguments.append(QStringLiteral("./..."));
        else invocation.arguments.append(profile.arguments);
        invocation.stage = profile.runner == RunnerType::GoBuild ? BuildExecutionCoordinator::tr("Go build") : BuildExecutionCoordinator::tr("Go tests");
        break;
    case RunnerType::Pytest: {
        QString python = profile.program;
        if (python.isEmpty()) {
            const QString virtualEnvironmentPython = QDir(root).filePath(QStringLiteral(".venv/Scripts/python.exe"));
            python = QFileInfo::exists(virtualEnvironmentPython) ? virtualEnvironmentPython : QStringLiteral("python");
        }
        tool = resolvedExecutable(python);
        if (tool.isEmpty()) return failure(BuildExecutionCoordinator::tr("Python is not installed or the configured environment could not be found."), python, QStringLiteral("resolve Python"));
        invocation.executable = tool;
        invocation.arguments = {QStringLiteral("-m"), QStringLiteral("pytest"), QStringLiteral("--junitxml=%1").arg(
            QDir(logDirectory).filePath(QStringLiteral("buildtest-reports/%1.xml").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))))};
        invocation.reportPath = invocation.arguments.at(2).mid(QStringLiteral("--junitxml=").size());
        invocation.arguments.append(profile.arguments);
        invocation.stage = BuildExecutionCoordinator::tr("pytest");
        break;
    }
    case RunnerType::NpmScript:
        if (profile.target.trimmed().isEmpty() || profile.target.contains(QRegularExpression(QStringLiteral(R"(\s)"))))
            return failure(BuildExecutionCoordinator::tr("Choose one exact npm script name in the profile."), profile.target, QStringLiteral("validate npm script"));
        tool = resolvedExecutable(QStringLiteral("npm"));
        if (tool.isEmpty()) return failure(BuildExecutionCoordinator::tr("npm is not installed or could not be found on PATH."), {}, QStringLiteral("resolve npm"));
        invocation.executable = tool;
        invocation.arguments = {QStringLiteral("run"), profile.target};
        invocation.arguments.append(profile.arguments);
        invocation.stage = BuildExecutionCoordinator::tr("npm script");
        break;
    case RunnerType::MakeTarget:
        if (!safeMakeTarget(profile.target)) return failure(BuildExecutionCoordinator::tr("The Make target contains unsupported characters."), profile.target, QStringLiteral("validate Make target"));
        tool = resolvedExecutable(profile.program.isEmpty() ? QStringLiteral("make") : profile.program);
        if (tool.isEmpty()) return failure(BuildExecutionCoordinator::tr("Make is not installed or could not be found on PATH."), profile.program, QStringLiteral("resolve Make"));
        invocation.executable = tool; invocation.arguments = {profile.target};
        invocation.arguments.append(profile.arguments);
        invocation.stage = BuildExecutionCoordinator::tr("Make target");
        break;
    case RunnerType::Custom:
        tool = resolvedExecutable(profile.program);
        if (tool.isEmpty()) return failure(BuildExecutionCoordinator::tr("The custom executable could not be found."), profile.program, QStringLiteral("resolve custom command"));
        invocation.executable = tool; invocation.arguments = profile.arguments;
        invocation.stage = BuildExecutionCoordinator::tr("Custom command");
        break;
    }
    return shared::common::Result<CommandInvocation>::success(std::move(invocation));
}

} // namespace devhub::application::buildtest::detail
