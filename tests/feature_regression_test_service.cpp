#include "feature_regression_test.h"

void FeatureRegressionTest::failedLaunchCanRetryAndStop()
{
        QTemporaryDir root;
        ServiceRepository repository;
        QProcessLauncher launcher;
        ServiceCoordinator coordinator(repository, launcher);
        const auto service = definition(QStringLiteral("missing"), root.path());
        QVERIFY(coordinator.start(service, root.path()));
        QTRY_COMPARE(coordinator.states().first().lifecycle, ServiceLifecycleState::Failed);
        QVERIFY(coordinator.start(service, root.path()));
        QTRY_COMPARE(coordinator.states().first().lifecycle, ServiceLifecycleState::Failed);
        QVERIFY(coordinator.stop(service.id));
        QVERIFY(!coordinator.hasRunningServices());
    }

void FeatureRegressionTest::startAllStartsEveryLongRunningService()
{
        QTemporaryDir root;
        ServiceRepository repository;
        FakeLauncher launcher;
        ServiceCoordinator coordinator(repository, launcher);
        QVector<domain::services::ServiceDefinition> services;
        for (int i = 0; i < 5; ++i)
            services.append(definition(QString::number(i), root.path()));
        coordinator.startAll(services, root.path(), 3);
        QCOMPARE(launcher.launches, 3);
        QTRY_COMPARE(launcher.launches, 5);
        coordinator.stopAll();
        QTRY_VERIFY(!coordinator.hasRunningServices());
    }

void FeatureRegressionTest::stoppingBeforeLaunchFailsDoesNotHang()
{
        QTemporaryDir root;
        ServiceRepository repository;
        QProcessLauncher launcher;
        ServiceCoordinator coordinator(repository, launcher);
        const auto service = definition(QStringLiteral("missing"), root.path());
        QVERIFY(coordinator.start(service, root.path()));
        QVERIFY(coordinator.stop(service.id));
        QTRY_VERIFY(!coordinator.hasRunningServices());
        QVERIFY(coordinator.start(service, root.path()));
        QTRY_COMPARE(coordinator.states().first().lifecycle, ServiceLifecycleState::Failed);
    }

void FeatureRegressionTest::stopAllCancelsQueuedStarts()
{
        QTemporaryDir root;
        ServiceRepository repository;
        FakeLauncher launcher;
        launcher.autoStart = false;
        ServiceCoordinator coordinator(repository, launcher);
        QVector<domain::services::ServiceDefinition> services;
        for (int i = 0; i < 5; ++i)
            services.append(definition(QString::number(i), root.path()));
        coordinator.startAll(services, root.path(), 3);
        coordinator.stopAll();
        QTest::qWait(250);
        QCOMPARE(launcher.launches, 3);
        QVERIFY(!coordinator.hasRunningServices());
    }

void FeatureRegressionTest::stopCancelsScheduledRestart()
{
        QTemporaryDir root;
        ServiceRepository repository;
        QProcessLauncher launcher;
        ServiceCoordinator coordinator(repository, launcher);
        auto service = definition(QStringLiteral("missing"), root.path());
        service.restartPolicy = domain::services::RestartPolicy::Always;
        QVERIFY(coordinator.start(service, root.path()));
        QTRY_COMPARE(coordinator.states().first().lifecycle, ServiceLifecycleState::Failed);
        coordinator.stopAll();
        QSignalSpy states(&coordinator, &ServiceCoordinator::stateChanged);
        QTest::qWait(1200);
        QCOMPARE(states.size(), 0);
    }

void FeatureRegressionTest::windowsManagedServiceStopsSpawnedChildren()
{
#ifdef Q_OS_WIN
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString powershell = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
        QVERIFY(!powershell.isEmpty());
        const QString pidFile = root.filePath(QStringLiteral("child.pid"));
        QString escapedPidFile = pidFile; escapedPidFile.replace(QLatin1Char('\''), QStringLiteral("''"));
        QString escapedPowerShell = powershell; escapedPowerShell.replace(QLatin1Char('\''), QStringLiteral("''"));
        const QString script = QStringLiteral("$child = Start-Process -FilePath '%1' -ArgumentList '-NoProfile -NonInteractive -Command Start-Sleep -Seconds 60' -PassThru -WindowStyle Hidden; "
            "[IO.File]::WriteAllText('%2', [string]$child.Id); Start-Sleep -Seconds 60").arg(escapedPowerShell, escapedPidFile);
        domain::services::ServiceDefinition definition;
        definition.program = powershell;
        definition.arguments = {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-Command"), script};
        definition.workingDirectory = root.path();
        application::services::QProcessManagedProcess process(definition);
        QSignalSpy started(&process, &application::services::IManagedProcess::started);
        QSignalSpy finished(&process, &application::services::IManagedProcess::finished);
        process.start();
        QTRY_VERIFY_WITH_TIMEOUT(started.size() == 1 && QFileInfo::exists(pidFile), 5000);
        QFile childPidFile(pidFile); QVERIFY(childPidFile.open(QIODevice::ReadOnly));
        bool pidOk = false; const DWORD childPid = childPidFile.readAll().trimmed().toUInt(&pidOk); QVERIFY(pidOk && childPid > 0);
        DWORD childOpenError = ERROR_SUCCESS;
        DWORD childWaitResult = WAIT_FAILED;
        auto childAlive = [childPid, &childOpenError, &childWaitResult] {
            HANDLE child = OpenProcess(SYNCHRONIZE, FALSE, childPid);
            if (!child) { childOpenError = GetLastError(); return false; }
            childWaitResult = WaitForSingleObject(child, 0);
            CloseHandle(child); return childWaitResult == WAIT_TIMEOUT;
        };
        const bool childWasAlive = childAlive();
        process.stop(100);
        QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 1, 5000);
        QVERIFY2(childWasAlive, qPrintable(QStringLiteral("Could not confirm the child was alive before stop (OpenProcess error %1, wait result %2).")
            .arg(childOpenError).arg(childWaitResult)));
        QTRY_VERIFY_WITH_TIMEOUT(!childAlive(), 3000);
#else
        QSKIP("Windows Job Object process-tree behavior is Windows-specific.");
#endif
    }

