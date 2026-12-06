#include "reliability_test.h"

void ReliabilityTest::workspaceRemovalCancelsLateTasksAndBlocksNewWork()
{
        shared::identifiers::UuidIdGenerator ids;
        application::tasks::TaskScheduler scheduler(ids, 1);
        const QUuid workspaceId(QStringLiteral("c1111111-1111-4111-8111-111111111111"));
        application::tasks::TaskRequest request;
        request.moduleKey = QStringLiteral("workspace-removal-regression");
        request.workspaceId = workspaceId;
        request.generation = 1;
        QSemaphore entered;
        QSemaphore release;
        bool lateCallback = false;
        (void)scheduler.submit<int>(request, [&entered, &release](const application::tasks::TaskContext&) {
            entered.release();
            release.acquire();
            return Result<int>::success(1);
        }, [&lateCallback](auto) { lateCallback = true; });
        QVERIFY(entered.tryAcquire(1, 1000));
        scheduler.cancelWorkspace(workspaceId);
        release.release();
        QTRY_VERIFY_WITH_TIMEOUT(scheduler.activeTaskCount() == 0, 2000);
        QVERIFY(!lateCallback);

        bool rejected = false;
        (void)scheduler.submit<int>(request,
            [](const application::tasks::TaskContext&) { return Result<int>::success(2); },
            [&rejected](auto outcome) {
                rejected = std::holds_alternative<Result<int>>(outcome)
                    && !std::get<Result<int>>(outcome);
            });
        QTRY_VERIFY_WITH_TIMEOUT(rejected, 1000);
        scheduler.setWorkspaceBlocked(workspaceId, false);
        request.generation = 2;
        bool restoredWorkRan = false;
        (void)scheduler.submit<int>(request,
            [](const application::tasks::TaskContext&) { return Result<int>::success(3); },
            [&restoredWorkRan](auto outcome) {
                restoredWorkRan = std::holds_alternative<Result<int>>(outcome)
                    && static_cast<bool>(std::get<Result<int>>(outcome));
            });
        QTRY_VERIFY_WITH_TIMEOUT(restoredWorkRan, 1000);
    }

void ReliabilityTest::portMonitorDestructionWaitsForProvider()
{
        struct Provider final : application::ports::IPortProvider
        {
            QSemaphore entered, release;
            std::atomic_bool finished{false};
            Result<QVector<application::ports::PortRecord>> enumerate() override
            {
                entered.release();
                release.acquire();
                finished = true;
                return Result<QVector<application::ports::PortRecord>>::success({});
            }
        } provider;
        struct Inspector final : application::ports::IProcessInspector
        {
            Result<application::ports::ProcessDetails> inspect(quint32) override
            {
                return Result<application::ports::ProcessDetails>::failure(ioError());
            }
        } inspector;
        auto monitor =
            std::make_unique<application::ports::PortMonitorService>(provider, inspector);
        QVERIFY(monitor->refresh());
        const bool entered = provider.entered.tryAcquire(1, 5000);
        if (!entered)
            provider.release.release();
        QVERIFY(entered);
        std::thread release(
            [&]
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                provider.release.release();
            });
        monitor.reset();
        const bool completedBeforeDestruction = provider.finished.load();
        release.join();
        QThreadPool::globalInstance()->waitForDone();
        QVERIFY(completedBeforeDestruction);
    }

void ReliabilityTest::shutdownWaitsForPasswordWorkerAndDropsCallback_data()
{
        QTest::addColumn<int>("stage");
        QTest::newRow("hash") << 0;
        QTest::newRow("verify") << 1;
        QTest::newRow("rehash-check") << 2;
        QTest::newRow("rehash") << 3;
    }

void ReliabilityTest::shutdownWaitsForPasswordWorkerAndDropsCallback()
{
        QFETCH(int, stage);
        struct Hasher final : application::security::PasswordHasher
        {
            int stage = 0;
            mutable QSemaphore entered, release;
            mutable std::atomic_bool finished{false};
            void block() const
            {
                entered.release();
                release.acquire();
                finished = true;
            }
            Result<domain::account::PasswordVerifier>
            hash(const application::security::SecurePasswordBuffer &) const override
            {
                if (stage == 0 || stage == 3)
                    block();
                return Result<domain::account::PasswordVerifier>::failure(ioError());
            }
            Result<bool> verify(const application::security::SecurePasswordBuffer &,
                                const domain::account::PasswordVerifier &) const override
            {
                if (stage == 1)
                    block();
                return Result<bool>::success(true);
            }
            Result<bool> needsRehash(const domain::account::PasswordVerifier &) const override
            {
                if (stage == 2)
                    block();
                return Result<bool>::success(stage == 3);
            }
        } hasher;
        hasher.stage = stage;
        shared::identifiers::UuidIdGenerator ids;
        auto scheduler = std::make_unique<application::tasks::TaskScheduler>(ids, 1);
        auto service =
            std::make_unique<application::security::PasswordTaskService>(*scheduler, hasher);
        bool callback = false;
        if (stage == 0)
        {
            (void)service->hashPassword(QStringLiteral("test password"),
                                        [&](auto) { callback = true; });
        }
        else
        {
            auto verifier =
                domain::account::PasswordVerifier::fromStorage(QStringLiteral("test verifier"), 1);
            QVERIFY(verifier);
            (void)service->verifyPassword(QStringLiteral("test password"),
                                          std::move(verifier).value(),
                                          [&](auto) { callback = true; });
        }
        const bool entered = hasher.entered.tryAcquire(1, 5000);
        if (!entered)
            hasher.release.release();
        QVERIFY(entered);
        std::thread release(
            [&]
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                hasher.release.release();
            });
        service.reset();
        scheduler.reset();
        const bool completedBeforeDestruction = hasher.finished.load();
        release.join();
        QCoreApplication::processEvents();
        QVERIFY(completedBeforeDestruction);
        QVERIFY(!callback);
    }

