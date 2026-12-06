#include "infrastructure/codex/CodexRequestTracker.h"

#include <QtTest>

using devhub::infrastructure::codex::CodexRequestTracker;

class CodexRequestTrackerTest final : public QObject
{
    Q_OBJECT
private slots:
    void rejectsInvalidAndDuplicateIds()
    {
        CodexRequestTracker tracker;
        QVERIFY(!tracker.insert(0, pending(CodexRequestTracker::Operation::Account, 10)));
        QVERIFY(tracker.insert(1, pending(CodexRequestTracker::Operation::Account, 10)));
        QVERIFY(!tracker.insert(1, pending(CodexRequestTracker::Operation::TurnStart, 10)));
        QCOMPARE(tracker.size(), 1);
        QVERIFY(tracker.contains(CodexRequestTracker::Operation::Account));
        QVERIFY(!tracker.contains(CodexRequestTracker::Operation::TurnStart));
    }

    void responseCanCompleteOnlyOnce()
    {
        CodexRequestTracker tracker;
        QVERIFY(tracker.insert(42, pending(CodexRequestTracker::Operation::ThreadRead, 50)));

        const auto request = tracker.take(42);
        QVERIFY(request.has_value());
        QCOMPARE(request->operation, CodexRequestTracker::Operation::ThreadRead);
        QCOMPARE(request->deadline, 50);
        QVERIFY(!tracker.take(42).has_value());
        QVERIFY(tracker.empty());
    }

    void expiryUsesTheAcknowledgementDeadline()
    {
        CodexRequestTracker tracker;
        QVERIFY(tracker.insert(1, pending(CodexRequestTracker::Operation::Account, 10)));
        QVERIFY(tracker.insert(2, pending(CodexRequestTracker::Operation::TurnStart, 20)));

        QCOMPARE(tracker.expiredIds(9).size(), 0);
        const auto atDeadline = tracker.expiredIds(10);
        QCOMPARE(atDeadline.size(), 1);
        QCOMPARE(atDeadline.first(), qint64(1));
        QCOMPARE(tracker.size(), 2); // Expiry discovery does not consume requests.
        QVERIFY(tracker.take(atDeadline.first()).has_value());
        QVERIFY(!tracker.take(atDeadline.first()).has_value());
    }

    void takingOperationPreservesOtherRequests()
    {
        CodexRequestTracker tracker;
        QVERIFY(tracker.insert(1, pending(CodexRequestTracker::Operation::Account, 10)));
        QVERIFY(tracker.insert(2, pending(CodexRequestTracker::Operation::TurnStart, 20)));

        const auto accounts = tracker.take(CodexRequestTracker::Operation::Account);
        QCOMPARE(accounts.size(), 1);
        QCOMPARE(accounts.first().first, qint64(1));
        QCOMPARE(accounts.first().second.operation, CodexRequestTracker::Operation::Account);
        QCOMPARE(tracker.size(), 1);
        QVERIFY(!tracker.contains(CodexRequestTracker::Operation::Account));
        QVERIFY(tracker.contains(CodexRequestTracker::Operation::TurnStart));
    }

    void clearReturnsEveryRequestOnce()
    {
        CodexRequestTracker tracker;
        QVERIFY(tracker.insert(1, pending(CodexRequestTracker::Operation::Account, 10)));
        QVERIFY(tracker.insert(2, pending(CodexRequestTracker::Operation::TurnStart, 20)));
        const auto all = tracker.takeAll();
        QCOMPARE(all.size(), 2);
        QVERIFY(tracker.empty());
        QVERIFY(tracker.takeAll().isEmpty());
    }

private:
    static CodexRequestTracker::Pending pending(CodexRequestTracker::Operation operation, qint64 deadline)
    {
        return {operation, deadline, 1, 1, QStringLiteral("thread"), QStringLiteral("argument")};
    }
};

QTEST_GUILESS_MAIN(CodexRequestTrackerTest)
#include "codex_request_tracker_test.moc"
