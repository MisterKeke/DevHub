#pragma once

#include "BuildExecutionCoordinator.h"

#include <functional>

namespace devhub::application::buildtest::detail {

using WorkspacePathValidator = std::function<bool(const QString&, const QString&, bool, QString*)>;

[[nodiscard]] shared::common::Result<CommandInvocation> resolveRunner(
    const BuildProfile& profile, const QString& canonicalWorkspaceRoot, QString workingDirectory,
    bool rebuild, const QString& logDirectory, const WorkspacePathValidator& pathWithinWorkspace);

} // namespace devhub::application::buildtest::detail
