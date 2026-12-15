// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QList>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class WindowListWidget;
class FileReportDialog;

namespace lm
{

/** The dialog shown, or handed to answer here (for tests; an empty
    function shows it again): whether it was accepted. */
bool runFileReportDialog(FileReportDialog &dialog);
void setFileReportDialogForTest(std::function<bool(FileReportDialog *dialog)> answer);

} // namespace lm

/**
 * WinMerge's "File Compare Report" dialog (FileCmpReportDlg.cpp): the open
 * comparisons to put in the report, the active one checked; the file it
 * goes to (the folder report's history); the clipboard, opening it, and
 * every page of the images. The options and the history are saved on OK,
 * which checks nothing.
 */
class FileReportDialog : public QDialog
{
	Q_OBJECT
public:
	struct Item
	{
		QString title;
		QWidget *view = nullptr;
		bool checked = false;
		QIcon icon;
	};

	explicit FileReportDialog(const QList<Item> &items, QWidget *parent = nullptr);

	/** What OK left (FileCmpReportDlg::m_options). */
	QString reportFile() const { return m_reportFile; }
	bool copyToClipboard() const { return m_copy; }
	bool openReport() const { return m_open; }
	/** The comparisons checked, in the list's order. */
	QList<QWidget *> selectedViews() const { return m_selected; }

	WindowListWidget *listForTest() const { return m_list; }
	void setRowCheckedForTest(int row, bool checked);
	QComboBox *fileField() const { return m_file; }
	QCheckBox *copyToClipboardBox() const { return m_copyToClipboard; }
	QCheckBox *openReportBox() const { return m_openReport; }
	QCheckBox *includeAllImagePagesBox() const { return m_includeAllPages; }
	QLabel *infoLabel() const { return m_info; }

	void accept() override;

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void browse();

	QList<Item> m_items;
	WindowListWidget *m_list = nullptr;
	QComboBox *m_file = nullptr;
	QCheckBox *m_copyToClipboard = nullptr;
	QCheckBox *m_openReport = nullptr;
	QCheckBox *m_includeAllPages = nullptr;
	QLabel *m_info = nullptr;
	QString m_reportFile;
	bool m_copy = false;
	bool m_open = false;
	QList<QWidget *> m_selected;
};
