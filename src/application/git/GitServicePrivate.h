#pragma once

#include "GitCommandRunner.h"
#include "../../domain/errors/AppError.h"

#include <mutex>

namespace devhub::application::git::service_detail {

[[nodiscard]] std::mutex& mutationLockFor(const QString& directory);
[[nodiscard]] bool acquireMutationLock(std::unique_lock<std::mutex>& lock,
                                       const tasks::CancellationToken& cancellation);
[[nodiscard]] domain::errors::AppError commandError(const GitCommandResult& result, const QString& operation);
[[nodiscard]] domain::errors::AppError invalidGitInput(const QString& message, const QString& operation);
[[nodiscard]] bool validBranchName(const GitCommandRunner& runner, const QString& directory, const QString& value,
                                   const tasks::CancellationToken& cancellation);
[[nodiscard]] bool validRemote(const GitCommandRunner& runner, const QString& directory, const QString& value,
                               const tasks::CancellationToken& cancellation);

} // namespace devhub::application::git::service_detail
