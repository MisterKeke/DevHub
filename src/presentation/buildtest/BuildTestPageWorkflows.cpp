#include "BuildTestPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace devhub::presentation::buildtest {
using namespace application::buildtest;

void BuildTestPage::manageProfiles()
{
    QDialog dialog(this); dialog.setWindowTitle(tr("Manage Build & Test Profiles"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* list = new QComboBox(&dialog);
    for (const BuildProfile& profile : m_profiles) list->addItem(QStringLiteral("%1 · %2").arg(profile.name, runnerName(profile.runner)), profile.id);
    layout->addWidget(list);
    auto* buttons = new QHBoxLayout(); auto* add = new QPushButton(tr("Add Profile…"), &dialog);
    auto* remove = new QPushButton(tr("Remove Selected"), &dialog); buttons->addWidget(add); buttons->addWidget(remove); buttons->addStretch();
    layout->addLayout(buttons);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, &dialog); layout->addWidget(close);
    connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(add, &QPushButton::clicked, &dialog, [this, &dialog] { dialog.hide(); createProfile(); dialog.show(); });
    connect(remove, &QPushButton::clicked, &dialog, [this, list, &dialog] {
        const QString id = list->currentData().toString();
        if (id.isEmpty() || m_defaultProfileIds.contains(id)) {
            QMessageBox::information(&dialog, tr("Built-in profile"), tr("Detected runner profiles are managed by the project configuration.")); return;
        }
        if (QMessageBox::question(&dialog, tr("Remove profile"), tr("Remove this workspace profile? Existing run history will be kept.")) != QMessageBox::Yes) return;
        auto removed = m_history.removeProfile(m_workspaceId, id);
        if (!removed) QMessageBox::warning(&dialog, tr("Could not remove profile"), removed.error().userMessage);
        reloadProfiles();
        list->clear(); for (const BuildProfile& item : m_profiles) list->addItem(item.name + QStringLiteral(" · ") + runnerName(item.runner), item.id);
    });
    (void)dialog.exec();
}

void BuildTestPage::createProfile()
{
    if (!m_project) return;
    QDialog dialog(this); dialog.setWindowTitle(tr("Add Build & Test Profile"));
    auto* form = new QFormLayout(&dialog);
    auto* name = new QLineEdit(&dialog);
    auto* runner = new QComboBox(&dialog);
    runner->addItem(tr("Custom command"), static_cast<int>(RunnerType::Custom));
    if (m_project->hasNode) runner->addItem(tr("Node.js script"), static_cast<int>(RunnerType::NpmScript));
    if (m_project->hasMake) runner->addItem(tr("Make target"), static_cast<int>(RunnerType::MakeTarget));
    if (m_project->hasGoModule || m_project->hasGoWorkspace) runner->addItem(tr("Go tests"), static_cast<int>(RunnerType::GoTest));
    auto* program = new QLineEdit(&dialog); program->setPlaceholderText(tr("Executable path or command name"));
    auto* script = new QComboBox(&dialog); script->addItems(m_project->nodeScripts);
    auto* target = new QLineEdit(&dialog); target->setPlaceholderText(tr("One target name"));
    auto* arguments = new QLineEdit(&dialog); arguments->setPlaceholderText(tr("Arguments, passed separately (no shell parsing)"));
    auto* working = new QLineEdit(m_workspaceRoot, &dialog);
    auto* workingBrowse = new QPushButton(tr("Browse…"), &dialog);
    auto* workingRow = new QHBoxLayout(); workingRow->addWidget(working, 1); workingRow->addWidget(workingBrowse);
    auto* testAction = new QCheckBox(tr("This profile runs automated tests"), &dialog);
    auto* goRace = new QCheckBox(tr("Enable Go race detector (requires CGO support)"), &dialog);
    auto* goArguments = new QLineEdit(QStringLiteral("./..."), &dialog);
    auto* timeout = new QSpinBox(&dialog); timeout->setRange(1, 86400); timeout->setValue(1800); timeout->setSuffix(tr(" seconds"));
    form->addRow(tr("Profile name"), name); form->addRow(tr("Runner"), runner); form->addRow(tr("Executable"), program);
    form->addRow(tr("Node script"), script); form->addRow(tr("Make target"), target); form->addRow(tr("Additional arguments"), arguments);
    form->addRow(tr("Go packages / flags"), goArguments); form->addRow(goRace);
    form->addRow(tr("Working directory"), workingRow); form->addRow(testAction); form->addRow(tr("Timeout"), timeout);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog); form->addRow(buttons);
    auto updateRunnerFields = [runner, program, script, target, arguments, goArguments, goRace, testAction] {
        const auto type = static_cast<RunnerType>(runner->currentData().toInt());
        program->setVisible(type == RunnerType::Custom);
        script->setVisible(type == RunnerType::NpmScript);
        target->setVisible(type == RunnerType::MakeTarget);
        arguments->setEnabled(type == RunnerType::Custom || type == RunnerType::NpmScript || type == RunnerType::MakeTarget);
        goArguments->setVisible(type == RunnerType::GoTest);
        goRace->setVisible(type == RunnerType::GoTest);
        goRace->setEnabled(type == RunnerType::GoTest);
        testAction->setEnabled(type == RunnerType::Custom || type == RunnerType::NpmScript || type == RunnerType::MakeTarget);
        if (type == RunnerType::GoTest) testAction->setChecked(true);
        if (type == RunnerType::NpmScript) testAction->setChecked(false);
    };
    connect(runner, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [updateRunnerFields] { updateRunnerFields(); });
    connect(workingBrowse, &QPushButton::clicked, &dialog, [&dialog, working] {
        const QString path = QFileDialog::getExistingDirectory(&dialog, QObject::tr("Choose working directory"), working->text());
        if (!path.isEmpty()) working->setText(path);
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, name, runner, script, target, program, arguments, working, testAction] {
        if (name->text().trimmed().isEmpty()) { QMessageBox::warning(&dialog, QObject::tr("Profile name required"), QObject::tr("Enter a profile name.")); return; }
        const auto type = static_cast<RunnerType>(runner->currentData().toInt());
        if (type == RunnerType::NpmScript && script->currentText().isEmpty()) { QMessageBox::warning(&dialog, QObject::tr("Script required"), QObject::tr("Select an existing npm script.")); return; }
        if (type == RunnerType::MakeTarget && target->text().trimmed().isEmpty()) { QMessageBox::warning(&dialog, QObject::tr("Target required"), QObject::tr("Enter one Make target.")); return; }
        if (type == RunnerType::Custom && program->text().trimmed().isEmpty()) { QMessageBox::warning(&dialog, QObject::tr("Executable required"), QObject::tr("Enter an executable.")); return; }
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    updateRunnerFields();
    if (dialog.exec() != QDialog::Accepted) return;
    BuildProfile profile;
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces); profile.workspaceId = m_workspaceId;
    profile.name = name->text().trimmed(); profile.runner = static_cast<RunnerType>(runner->currentData().toInt());
    profile.workingDirectory = working->text().trimmed(); profile.program = program->text().trimmed();
    profile.target = profile.runner == RunnerType::NpmScript ? script->currentText() : target->text().trimmed();
    profile.arguments = profile.runner == RunnerType::GoTest
        ? QProcess::splitCommand(goArguments->text()) : QProcess::splitCommand(arguments->text());
    profile.timeoutSeconds = timeout->value();
    profile.testAction = testAction->isChecked();
    if (profile.runner == RunnerType::GoTest) {
        if (goRace->isChecked()) profile.arguments.prepend(QStringLiteral("-race"));
        profile.testAction = true;
    }
    auto saved = m_history.saveProfile(profile);
    if (!saved) { QMessageBox::warning(this, tr("Could not save profile"), saved.error().userMessage); return; }
    reloadProfiles();
}

void BuildTestPage::showRunDetails(const QString& runId)
{
    auto results = m_history.testResults(m_workspaceId, runId);
    if (results) setTestResults(results.value());
    auto runs = m_history.recentRuns(m_workspaceId, 30);
    if (!runs) return;
    for (const BuildRun& run : runs.value()) {
        if (run.id != runId) continue;
        m_activeRunId = runId;
        m_displayedRunProfileId = run.profileId;
        if (run.testAction || isTestRunner(run.runner))
            m_resultSummary->setText(run.summary + QStringLiteral("\n") + m_resultSummary->text());
        else m_resultSummary->setText(run.summary);
        if (!run.logReference.isEmpty() && QFileInfo::exists(run.logReference)) {
            QFile file(run.logReference);
            if (file.open(QIODevice::ReadOnly)) {
                const bool truncated = file.size() > 2 * 1024 * 1024;
                file.seek(qMax<qint64>(0, file.size() - 2 * 1024 * 1024));
                QString text = QString::fromUtf8(file.read(2 * 1024 * 1024));
                if (truncated) text.prepend(tr("[Earlier output omitted to keep the view within 2 MiB]\n"));
                m_displayTruncated = truncated;
                m_output->setPlainText(text);
                file.close();
            }
        }
        break;
    }
}


} // namespace devhub::presentation::buildtest
