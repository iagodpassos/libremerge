// SPDX-License-Identifier: GPL-3.0-or-later
#include "MessageBoxes.h"

#include <cstdio>
#include <QCheckBox>
#include <QCoreApplication>
#include <QFile>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QSettings>
#include <QtConcurrent/QtConcurrent>

namespace
{

const QString kGroup = QStringLiteral("MessageBoxes/");
const QString kCreatePairFolder = QStringLiteral("CreatePairFolder"); // IDS_CREATE_PAIR_FOLDER
const QString kConfirmCloseWindowLongComparison
	= QStringLiteral("ConfirmCloseWindowLongComparison"); // IDS_CONFIRM_CLOSE_WINDOW_LONG_COMPARISON
const QString kSwitchFlatMode = QStringLiteral("SwitchFlatMode"); // IDS_SWITCH_FLAT_MODE
const QString kFilesSame = QStringLiteral("FilesSame");         // IDS_FILESSAME
const QString kFileToItself = QStringLiteral("FileToItself");   // IDS_FILE_TO_ITSELF
const QString kNumReplaced = QStringLiteral("NumReplaced");     // IDS_NUM_REPLACED
const QString kFileChangedRescan = QStringLiteral("FileChangedRescan"); // IDS_FILECHANGED_RESCAN
const QString kBackupFailedPrompt = QStringLiteral("BackupFailedPrompt"); // IDS_BACKUP_FAILED_PROMPT
const QString kSuggestIgnoreEol = QStringLiteral("SuggestIgnoreEol"); // IDS_SUGGEST_IGNOREEOL
const QString kConfirmCopyAllDiffs = QStringLiteral("ConfirmCopyAllDiffs"); // IDS_CONFIRM_COPY_ALL_DIFFS
const QString kOnlyDiffItemsConfirm = QStringLiteral("OnlyDiffItemsConfirm"); // IDS_ONLYDIFFITEMS_CONFIRM
const QString kReportFileOverwrite = QStringLiteral("ReportFileOverwrite"); // IDS_REPORT_FILEOVERWRITE
const QString kCannotCreateBinaryPatch = QStringLiteral("CannotCreateBinaryPatch"); // IDS_CANNOT_CREATE_BINARYPATCH
const QString kDiffFileOverwrite = QStringLiteral("DiffFileOverwrite"); // IDS_DIFF_FILEOVERWRITE
const QString kDiffSucceeded = QStringLiteral("DiffSucceeded"); // IDS_DIFF_SUCCEEDED

std::function<void(const QString &)> &sink()
{
	static std::function<void(const QString &)> function;
	return function;
}

std::function<bool(const QString &, bool *)> &questionSink()
{
	static std::function<bool(const QString &, bool *)> function;
	return function;
}

QString filesSameText()
{
	return QCoreApplication::translate("MessageBoxes", "Selected files are identical.");
}

QString fileToItselfText()
{
	return QCoreApplication::translate("MessageBoxes", "Same file is opened in both panes.");
}

QString numReplacedText()
{
	return QCoreApplication::translate("MessageBoxes", "Replaced %1 string(s).");
}

QString confirmCopyAllDiffsText()
{
	return QCoreApplication::translate("MessageBoxes", "Copy all differences to other file?");
}

QString suggestIgnoreEolText()
{
	return QCoreApplication::translate("MessageBoxes", "Files use different EOL.\n\n"
		"Treat all EOL as equivalent?\n\n"
		"Set 'Ignore EOL differences (Windows/Unix/Mac)' in Compare section of Options.");
}

QString onlyDiffItemsText()
{
	return QCoreApplication::translate("MessageBoxes",
		"Some selected items are identical or skipped.\nProcess only items with differences?");
}

QString reportFileOverwriteText()
{
	return QCoreApplication::translate("MessageBoxes", "Report file already exists. Overwrite?");
}

QString cannotCreateBinaryPatchText()
{
	return QCoreApplication::translate("MessageBoxes", "Cannot create patch from binary files.");
}

QString diffFileOverwriteText()
{
	return QCoreApplication::translate("MessageBoxes", "Patch file already exists. Overwrite?");
}

QString diffSucceededText()
{
	return QCoreApplication::translate("MessageBoxes", "Patch file written.");
}

QString createPairFolderText()
{
	return QCoreApplication::translate("MessageBoxes",
		"Create matching folder:\n%1\non the other side and open?");
}

QString confirmCloseWindowComparingText()
{
	return QCoreApplication::translate("MessageBoxes", "Close the folder comparison window?");
}

QString confirmCloseWindowLongComparisonText()
{
	return QCoreApplication::translate("MessageBoxes",
		"Close the folder comparison window, which took a long time?");
}

QString switchFlatModeText()
{
	return QCoreApplication::translate("MessageBoxes",
		"Some moved items have been merged.\n"
		"In Tree Mode, these items may appear in positions that do not reflect the actual folder structure, which can be confusing.\n"
		"Switch to Flat Mode?");
}

QString fileChangedRescanText()
{
	return QCoreApplication::translate("MessageBoxes",
		"Another application updated\n%1\nsince last scan.\n\nReload?");
}

QString backupFailedText()
{
	return QCoreApplication::translate("MessageBoxes",
		"Unable to backup original file:\n%1\n\nContinue anyway?");
}

/** A Yes/No warning box. With a key it carries WinMerge's "Don't ask this
    question again" (MB_DONT_ASK_AGAIN): ticked, the answer given is kept
    and comes back without asking. No is the default button with
    defaultNo (MB_DEFBUTTON2). */
bool askYesNo(QWidget *parent, const QString &text, const QString &key = QString(),
	bool defaultNo = false)
{
	if (!key.isEmpty())
	{
		const lm::MessageAnswer remembered = lm::rememberedAnswer(key);
		if (remembered == lm::AnswerYes || remembered == lm::AnswerNo)
			return remembered == lm::AnswerYes;
	}
	bool yes = false;
	bool dontAskAgain = false;
	if (questionSink())
	{
		yes = questionSink()(text, &dontAskAgain);
	}
	else
	{
		QMessageBox box(QMessageBox::Warning, QStringLiteral("LibreMerge"), text,
			QMessageBox::Yes | QMessageBox::No, parent);
		box.setWindowModality(Qt::WindowModal);
		if (defaultNo)
			box.setDefaultButton(QMessageBox::No);
		QCheckBox *dontAsk = nullptr;
		if (!key.isEmpty())
		{
			dontAsk = new QCheckBox(QCoreApplication::translate("MessageBoxes",
				"Don't ask this question again."), &box);
			box.setCheckBox(dontAsk);
		}
		yes = box.exec() == QMessageBox::Yes;
		dontAskAgain = dontAsk != nullptr && dontAsk->isChecked();
	}
	if (!key.isEmpty() && dontAskAgain)
		lm::setRememberedAnswer(key, yes ? lm::AnswerYes : lm::AnswerNo);
	return yes;
}

enum class Identity { Same, Different, Failed };

/** Byte by byte, like the BinaryCompare of WinMerge's AsyncCompareTask. */
Identity byteIdentity(const QStringList &paths)
{
	QFile first(paths.value(0));
	if (!first.open(QIODevice::ReadOnly))
		return Identity::Failed;
	for (int i = 1; i < paths.size(); ++i)
	{
		QFile other(paths.at(i));
		if (!other.open(QIODevice::ReadOnly))
			return Identity::Failed;
		if (other.size() != first.size())
			return Identity::Different;
		first.seek(0);
		while (!first.atEnd())
		{
			const QByteArray a = first.read(1 << 16);
			if (a != other.read(a.size()))
				return Identity::Different;
		}
	}
	return Identity::Same;
}

QString identityText(Identity identity)
{
	switch (identity)
	{
	case Identity::Same:
		return QCoreApplication::translate("MessageBoxes", "Selected files are identical (binary match).");
	case Identity::Different:
		return QCoreApplication::translate("MessageBoxes", "Selected files are identical (with current settings).\n"
			"But differ at the binary level.");
	case Identity::Failed:
		break;
	}
	return QCoreApplication::translate("MessageBoxes", "Selected files are identical (with current settings).\n"
		"But binary comparison failed.");
}

/** An information box with WinMerge's "Don't display this message
    again": ticking it hides the message under its key. While a check is
    pending the box shows its first text and switches on completion. */
void showHideable(QWidget *parent, const QString &key, const QString &text,
	QFuture<Identity> *pending = nullptr,
	QMessageBox::Icon icon = QMessageBox::Information)
{
	if (sink())
	{
		sink()(pending != nullptr ? identityText(pending->result()) : text);
		return;
	}
	QMessageBox box(icon, QStringLiteral("LibreMerge"), text,
		QMessageBox::Ok, parent);
	box.setWindowModality(Qt::WindowModal);
	auto *dontShow = new QCheckBox(QCoreApplication::translate("MessageBoxes", "Don't display this message again."), &box);
	box.setCheckBox(dontShow);
	QFutureWatcher<Identity> watcher;
	if (pending != nullptr)
	{
		QObject::connect(&watcher, &QFutureWatcher<Identity>::finished, &box,
			[&box, &watcher]() { box.setText(identityText(watcher.result())); });
		watcher.setFuture(*pending);
	}
	box.exec();
	if (dontShow->isChecked())
		lm::setMessageHidden(key, true);
}

} // namespace

namespace lm
{

QString answerText(MessageAnswer answer)
{
	switch (answer)
	{
	case AnswerOk: return QCoreApplication::translate("MessageBoxes", "OK");
	case AnswerYes: return QCoreApplication::translate("MessageBoxes", "Yes");
	case AnswerNo: return QCoreApplication::translate("MessageBoxes", "No");
	case NoAnswer: break;
	}
	return QString();
}

QList<HideableMessage> hideableMessages()
{
	// WinMerge's order (PropMessageBoxes.cpp)
	return {
		{ kCreatePairFolder, createPairFolderText(), { AnswerYes, AnswerNo } },
		{ kConfirmCloseWindowLongComparison, confirmCloseWindowLongComparisonText(),
			{ AnswerYes, AnswerNo } },
		{ kSwitchFlatMode, switchFlatModeText(), { AnswerYes, AnswerNo } },
		{ kFilesSame, filesSameText(), { AnswerOk } },
		{ kFileToItself, fileToItselfText(), { AnswerOk } },
		{ kNumReplaced, numReplacedText(), { AnswerOk } },
		{ kFileChangedRescan, fileChangedRescanText(), { AnswerYes, AnswerNo } },
		{ kBackupFailedPrompt, backupFailedText(), { AnswerYes, AnswerNo } },
		{ kSuggestIgnoreEol, suggestIgnoreEolText(), { AnswerYes, AnswerNo } },
		{ kConfirmCopyAllDiffs, confirmCopyAllDiffsText(), { AnswerYes, AnswerNo } },
		{ kOnlyDiffItemsConfirm, onlyDiffItemsText(), { AnswerYes, AnswerNo } },
		// the report dialog's
		{ kReportFileOverwrite, reportFileOverwriteText(), { AnswerYes, AnswerNo } },
		// the patch dialog's
		{ kCannotCreateBinaryPatch, cannotCreateBinaryPatchText(), { AnswerOk } },
		{ kDiffFileOverwrite, diffFileOverwriteText(), { AnswerYes, AnswerNo } },
		{ kDiffSucceeded, diffSucceededText(), { AnswerOk } },
	};
}

MessageAnswer rememberedAnswer(const QString &key)
{
	const QVariant value = QSettings().value(kGroup + key);
	if (!value.isValid())
		return NoAnswer;
	// 0.9.7 kept a hidden information box as a plain "true"
	const QString text = value.toString();
	if (text == QStringLiteral("true"))
		return AnswerOk;
	switch (text.toInt())
	{
	case AnswerOk: return AnswerOk;
	case AnswerYes: return AnswerYes;
	case AnswerNo: return AnswerNo;
	default: break;
	}
	return NoAnswer;
}

void setRememberedAnswer(const QString &key, MessageAnswer answer)
{
	QSettings settings;
	if (answer != NoAnswer)
		settings.setValue(kGroup + key, static_cast<int>(answer));
	else
		settings.remove(kGroup + key);
}

bool messageHidden(const QString &key)
{
	return rememberedAnswer(key) != NoAnswer;
}

void setMessageHidden(const QString &key, bool hidden)
{
	setRememberedAnswer(key, hidden ? AnswerOk : NoAnswer);
}

void resetHiddenMessages()
{
	for (const HideableMessage &message : hideableMessages())
		setRememberedAnswer(message.key, NoAnswer);
}

void showIdenticalMessage(QWidget *parent, const QStringList &paths,
	bool exactCheck, bool always)
{
	// the same path in two panes: a message of its own, so it can be
	// hidden alone (a case-insensitive match, as upstream's)
	bool samePath = false;
	for (int i = 0; i < paths.size() && !samePath; ++i)
		for (int j = i + 1; j < paths.size() && !samePath; ++j)
			samePath = !paths.at(i).isEmpty()
				&& paths.at(i).compare(paths.at(j), Qt::CaseInsensitive) == 0;
	if (samePath)
	{
		if (always)
			showInformation(parent, fileToItselfText());
		else if (!messageHidden(kFileToItself))
			showHideable(parent, kFileToItself, fileToItselfText());
		return;
	}
	if (always)
	{
		showInformation(parent, exactCheck ? identityText(byteIdentity(paths)) : filesSameText());
		return;
	}
	if (messageHidden(kFilesSame))
		return;
	if (!exactCheck)
	{
		showHideable(parent, kFilesSame, filesSameText());
		return;
	}
	QFuture<Identity> check = QtConcurrent::run([paths]() { return byteIdentity(paths); });
	if (sink())
		check.waitForFinished();
	showHideable(parent, kFilesSame,
		QCoreApplication::translate("MessageBoxes", "Selected files are identical (with current settings).\n"
			"Checking binary identity..."), &check);
}

void showNumReplaced(QWidget *parent, int count)
{
	if (!messageHidden(kNumReplaced))
		showHideable(parent, kNumReplaced, numReplacedText().arg(count));
}

void showInformation(QWidget *parent, const QString &text)
{
	if (sink())
	{
		sink()(text);
		return;
	}
	QMessageBox box(QMessageBox::Information, QStringLiteral("LibreMerge"), text,
		QMessageBox::Ok, parent);
	box.setWindowModality(Qt::WindowModal);
	box.exec();
}

void showWarning(QWidget *parent, const QString &text)
{
	if (sink())
	{
		sink()(text);
		return;
	}
	QMessageBox box(QMessageBox::Warning, QStringLiteral("LibreMerge"), text,
		QMessageBox::Ok, parent);
	box.setWindowModality(Qt::WindowModal);
	box.exec();
}

void showError(QWidget *parent, const QString &text)
{
	if (sink())
	{
		sink()(text);
		return;
	}
	QMessageBox box(QMessageBox::Critical, QStringLiteral("LibreMerge"), text,
		QMessageBox::Ok, parent);
	box.setWindowModality(Qt::WindowModal);
	box.exec();
}

bool askWarning(QWidget *parent, const QString &text)
{
	return askYesNo(parent, text);
}

bool askCloseComparingWindow(QWidget *parent)
{
	// an unattended run's box answers Cancel, which is not the No that
	// keeps the window (CMergeApp::DoMessageBox)
	if (unattended())
	{
		reportUnattended(confirmCloseWindowComparingText(), true);
		return true;
	}
	return askYesNo(parent, confirmCloseWindowComparingText());
}

bool askCloseLongComparisonWindow(QWidget *parent)
{
	// as above, before any kept answer is looked at
	if (unattended())
	{
		reportUnattended(confirmCloseWindowLongComparisonText(), true);
		return true;
	}
	if (askYesNo(parent, confirmCloseWindowLongComparisonText(), kConfirmCloseWindowLongComparison))
		return true;
	// No cancels this close only: it is never kept, the one "Don't ask
	// this question again" just stored or the Options page's
	if (rememberedAnswer(kConfirmCloseWindowLongComparison) == AnswerNo)
		setRememberedAnswer(kConfirmCloseWindowLongComparison, NoAnswer);
	return false;
}

bool askSwitchFlatMode(QWidget *parent)
{
	return askYesNo(parent, switchFlatModeText(), kSwitchFlatMode);
}

bool askReloadChangedFile(QWidget *parent, const QString &path)
{
	return askYesNo(parent, fileChangedRescanText().arg(path), kFileChangedRescan);
}

namespace
{
bool &unattendedFlag()
{
	static bool flag = false;
	return flag;
}
} // namespace

void setUnattended(bool on)
{
	unattendedFlag() = on;
	if (on)
	{
		setMessageSinkForTest([](const QString &text) { reportUnattended(text, false); });
		setQuestionSinkForTest([](const QString &text, bool *) {
			reportUnattended(text, true);
			return false;
		});
	}
}

bool unattended()
{
	return unattendedFlag();
}

void reportUnattended(const QString &text, bool question)
{
	fprintf(stderr, "%s%s\n", qPrintable(text), question ? ": Cancel" : "");
}

bool askContinueWithoutBackup(QWidget *parent, const QString &file)
{
	return askYesNo(parent, backupFailedText().arg(file), kBackupFailedPrompt);
}

bool askCreatePairFolder(QWidget *parent, const QString &path)
{
	return askYesNo(parent, createPairFolderText().arg(path), kCreatePairFolder);
}

bool askSuggestIgnoreEol(QWidget *parent, bool *remembered)
{
	const bool yes = askYesNo(parent, suggestIgnoreEolText(), kSuggestIgnoreEol);
	if (remembered != nullptr)
		*remembered = rememberedAnswer(kSuggestIgnoreEol) != NoAnswer;
	return yes;
}

bool askCopyAllDiffs(QWidget *parent)
{
	return askYesNo(parent, confirmCopyAllDiffsText(), kConfirmCopyAllDiffs, true);
}

std::optional<bool> askOnlyDiffItems(QWidget *parent)
{
	const MessageAnswer remembered = rememberedAnswer(kOnlyDiffItemsConfirm);
	if (remembered == AnswerYes || remembered == AnswerNo)
		return remembered == AnswerYes;
	bool yes = false;
	bool dontAskAgain = false;
	if (questionSink())
	{
		yes = questionSink()(onlyDiffItemsText(), &dontAskAgain);
	}
	else
	{
		QMessageBox box(QMessageBox::Warning, QStringLiteral("LibreMerge"), onlyDiffItemsText(),
			QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, parent);
		box.setWindowModality(Qt::WindowModal);
		auto *dontAsk = new QCheckBox(QCoreApplication::translate("MessageBoxes",
			"Don't ask this question again."), &box);
		box.setCheckBox(dontAsk);
		const int answer = box.exec();
		// Cancel, or the box closed: nothing kept
		if (answer != QMessageBox::Yes && answer != QMessageBox::No)
			return std::nullopt;
		yes = answer == QMessageBox::Yes;
		dontAskAgain = dontAsk->isChecked();
	}
	if (dontAskAgain)
		setRememberedAnswer(kOnlyDiffItemsConfirm, yes ? AnswerYes : AnswerNo);
	return yes;
}

bool askOverwriteReportFile(QWidget *parent)
{
	return askYesNo(parent, reportFileOverwriteText(), kReportFileOverwrite);
}

bool askOverwritePatchFile(QWidget *parent)
{
	return askYesNo(parent, diffFileOverwriteText(), kDiffFileOverwrite);
}

void showPatchWritten(QWidget *parent, const QString &path)
{
	if (!messageHidden(kDiffSucceeded))
		showHideable(parent, kDiffSucceeded, diffSucceededText() + QLatin1Char('\n') + path);
}

void showCannotCreateBinaryPatch(QWidget *parent)
{
	// with WinMerge's "Don't display this message again", which its
	// Options page offers for it, although its box has none
	if (!messageHidden(kCannotCreateBinaryPatch))
		showHideable(parent, kCannotCreateBinaryPatch, cannotCreateBinaryPatchText(),
			nullptr, QMessageBox::Warning);
}

bool askQuestion(QWidget *parent, const QString &text)
{
	return askYesNo(parent, text);
}

bool askOverwriteChangedFile(QWidget *parent, const QString &path)
{
	return askYesNo(parent, QCoreApplication::translate("MessageBoxes",
		"Another application updated\n%1\nsince LibreMerge loaded it.\n\nOverwrite?")
		.arg(path));
}

bool askRefreshFolderCompares(QWidget *parent)
{
	return askYesNo(parent, QCoreApplication::translate("MessageBoxes",
		"Filters updated. Refresh all open folder compares?\n\n"
		"Select 'No' to refresh later."));
}

void setMessageSinkForTest(std::function<void(const QString &)> function)
{
	sink() = std::move(function);
}

void setQuestionSinkForTest(std::function<bool(const QString &, bool *)> function)
{
	questionSink() = std::move(function);
}

} // namespace lm
