// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "FolderReport.h"

#include <QDialog>

#include <functional>

class FolderReportDialog;

class QCheckBox;
class QComboBox;

namespace lm
{

/** What the report dialog leaves (DirCmpReportDlg's members). */
struct ReportSettings
{
	ReportType type = ReportType::CommaList;
	QString file;
	bool copyToClipboard = false;
	bool openReport = false;
	bool includeFileReport = false;
};

/** The options the report takes, as saved (LoadSettings): what -or
    writes with, the dialog skipped. */
ReportSettings savedReportSettings();

/** The dialog shown, or handed to answer here (for tests; an empty
    function shows it again): whether it was accepted. */
bool runReportDialog(FolderReportDialog &dialog);
void setReportDialogForTest(std::function<bool(FolderReportDialog *dialog)> answer);

/** The report file's history, as both report dialogs fill their field
    (CSuperComboBox::LoadState "ReportFiles"): the list, and whether the
    field was left empty. */
QStringList reportFileHistory();
bool reportFileLeftEmpty();
/** SaveState: what the field holds first, then the rest. */
void saveReportFileHistory(const QString &text);

/** The history of the report file's field (CSuperComboBox "ReportFiles"),
    which Clear all recent items empties. */
QString reportHistoryGroup();

} // namespace lm

/**
 * WinMerge's "Folder Compare Report" dialog (DirCmpReportDlg.cpp): the
 * file the report goes to, its style, the clipboard and whether it opens
 * once written. The options and the field's history are saved on OK.
 */
class FolderReportDialog : public QDialog
{
	Q_OBJECT
public:
	explicit FolderReportDialog(QWidget *parent = nullptr);

	lm::ReportSettings settings() const { return m_settings; }

	QComboBox *fileField() const { return m_file; }
	QComboBox *styleField() const { return m_style; }
	QCheckBox *copyToClipboardBox() const { return m_copyToClipboard; }
	QCheckBox *openReportBox() const { return m_openReport; }
	QCheckBox *includeFileReportBox() const { return m_includeFileReport; }
	void accept() override;

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void browse();

	QComboBox *m_file = nullptr;
	QComboBox *m_style = nullptr;
	QCheckBox *m_copyToClipboard = nullptr;
	QCheckBox *m_openReport = nullptr;
	QCheckBox *m_includeFileReport = nullptr;
	lm::ReportSettings m_settings;
};
