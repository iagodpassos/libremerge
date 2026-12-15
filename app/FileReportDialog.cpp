// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "FileReportDialog.h"
#include "FileOps.h"
#include "FolderReport.h"
#include "FolderReportDialog.h"
#include "WindowListWidget.h"

#include "OptionsDef.h"
#include "OptionsMgr.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDropEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

namespace lm
{

namespace
{
std::function<bool(FileReportDialog *)> &dialogForTest()
{
	static std::function<bool(FileReportDialog *)> answer;
	return answer;
}
} // namespace

bool runFileReportDialog(FileReportDialog &dialog)
{
	if (dialogForTest())
		return dialogForTest()(&dialog);
	return dialog.exec() == QDialog::Accepted;
}

void setFileReportDialogForTest(std::function<bool(FileReportDialog *)> answer)
{
	dialogForTest() = std::move(answer);
}

} // namespace lm

FileReportDialog::FileReportDialog(const QList<Item> &items, QWidget *parent)
	: QDialog(parent)
	, m_items(items)
{
	setObjectName(QStringLiteral("fileReportDialog"));
	setWindowModality(Qt::WindowModal);
	setWindowTitle(tr("File Compare Report"));
	COptionsMgr *options = GetOptionsMgr();

	auto *layout = new QVBoxLayout(this);
	layout->addWidget(new QLabel(tr("Comparisons to include:"), this));
	m_list = new WindowListWidget(this);
	m_list->setObjectName(QStringLiteral("reportWindowList"));
	for (const Item &item : m_items)
		m_list->addRow(item.title, item.checked, item.icon);
	layout->addWidget(m_list, 1);

	auto *fileLabel = new QLabel(tr("Report &file:"), this);
	layout->addWidget(fileLabel);
	auto *fileRow = new QHBoxLayout;
	m_file = new QComboBox(this);
	m_file->setObjectName(QStringLiteral("reportFile"));
	m_file->setEditable(true);
	m_file->setInsertPolicy(QComboBox::NoInsert);
	m_file->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_file->setMinimumContentsLength(40);
	m_file->lineEdit()->installEventFilter(this);
	m_file->lineEdit()->setAcceptDrops(true);
	fileLabel->setBuddy(m_file);
	fileRow->addWidget(m_file, 1);
	auto *browseButton = new QPushButton(tr("&Browse..."), this);
	browseButton->setAutoDefault(false);
	connect(browseButton, &QPushButton::clicked, this, &FileReportDialog::browse);
	fileRow->addWidget(browseButton);
	layout->addLayout(fileRow);

	m_copyToClipboard = new QCheckBox(tr("&Copy to clipboard"), this);
	m_copyToClipboard->setObjectName(QStringLiteral("reportCopyToClipboard"));
	// a double click on it empties the report file's field
	m_copyToClipboard->installEventFilter(this);
	layout->addWidget(m_copyToClipboard);
	m_openReport = new QCheckBox(tr("Open report after &generating"), this);
	m_openReport->setObjectName(QStringLiteral("reportOpen"));
	layout->addWidget(m_openReport);
	m_includeAllPages = new QCheckBox(tr("&Include all image pages"), this);
	m_includeAllPages->setObjectName(QStringLiteral("reportIncludeAllImagePages"));
	layout->addWidget(m_includeAllPages);
	// upstream's text holds "ⓘ" as six characters, the dialog puts
	// the sign in their place
	QString info = tr("\\u24D8 The report uses the current comparison settings.");
	info.replace(QStringLiteral("\\u24D8"), QString(QChar(0x24D8)));
	m_info = new QLabel(info, this);
	m_info->setObjectName(QStringLiteral("reportInfo"));
	m_info->setForegroundRole(QPalette::PlaceholderText);
	layout->addWidget(m_info);

	auto *buttons = new QHBoxLayout;
	buttons->addStretch(1);
	auto *ok = new QPushButton(tr("OK"), this);
	ok->setDefault(true);
	connect(ok, &QPushButton::clicked, this, &FileReportDialog::accept);
	auto *cancel = new QPushButton(tr("Cancel"), this);
	cancel->setAutoDefault(false);
	connect(cancel, &QPushButton::clicked, this, &FileReportDialog::reject);
#ifdef Q_OS_MACOS
	buttons->addWidget(cancel);
	buttons->addWidget(ok);
#else
	buttons->addWidget(ok);
	buttons->addWidget(cancel);
#endif
	layout->addLayout(buttons);

	// OnInitDialog: the boxes, then the folder report's history
	m_copyToClipboard->setChecked(options->GetBool(OPT_REPORTFILES_COPYTOCLIPBOARD));
	m_openReport->setChecked(options->GetBool(OPT_REPORTFILES_OPENREPORTFILE));
	m_includeAllPages->setChecked(options->GetBool(OPT_REPORTFILES_INCLUDEALLIMAGEPAGES));
	const QSignalBlocker blocker(m_file);
	const QStringList history = lm::reportFileHistory();
	m_file->addItems(history);
	if (!history.isEmpty() && !lm::reportFileLeftEmpty())
		m_file->setCurrentIndex(0);
	else
		m_file->setEditText(QString());
}

void FileReportDialog::setRowCheckedForTest(int row, bool checked)
{
	m_list->setRowChecked(row, checked);
}

void FileReportDialog::browse()
{
	// SelectFile: HTML files, ".htm" when the name has no extension
	QString path = lm::askSaveAsPath(this, tr("Save As"), m_file->currentText(),
		lm::reportFileFilter(lm::ReportType::SimpleHtml));
	if (path.isEmpty())
		return;
	if (QFileInfo(path).suffix().isEmpty())
		path += QStringLiteral(".htm");
	m_file->setEditText(QDir::toNativeSeparators(path));
}

void FileReportDialog::accept()
{
	// OnOK: no question asked, an empty file or list taken as they are
	m_reportFile = m_file->currentText();
	m_copy = m_copyToClipboard->isChecked();
	m_open = m_openReport->isChecked();
	m_selected.clear();
	for (int row = 0; row < m_items.size(); ++row)
		if (m_list->isRowChecked(row))
			m_selected.append(m_items.at(row).view);
	lm::saveReportFileHistory(m_reportFile);
	COptionsMgr *options = GetOptionsMgr();
	options->SaveOption(OPT_REPORTFILES_COPYTOCLIPBOARD, m_copy);
	options->SaveOption(OPT_REPORTFILES_OPENREPORTFILE, m_open);
	options->SaveOption(OPT_REPORTFILES_INCLUDEALLIMAGEPAGES, m_includeAllPages->isChecked());
	QDialog::accept();
}

bool FileReportDialog::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_copyToClipboard && event->type() == QEvent::MouseButtonDblClick)
	{
		// OnBtnDblclickCopyClipboard: "Erase report file name"
		m_file->setEditText(QString());
		return false;
	}
	if (watched == m_file->lineEdit())
	{
		const auto droppedFile = [](const QMimeData *data) {
			if (data != nullptr && data->hasUrls())
				for (const QUrl &url : data->urls())
					if (url.isLocalFile())
						return QDir::toNativeSeparators(url.toLocalFile());
			return QString();
		};
		if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove)
		{
			auto *drag = static_cast<QDropEvent *>(event);
			if (!droppedFile(drag->mimeData()).isEmpty())
			{
				drag->acceptProposedAction();
				return true;
			}
		}
		else if (event->type() == QEvent::Drop)
		{
			auto *drop = static_cast<QDropEvent *>(event);
			const QString path = droppedFile(drop->mimeData());
			if (!path.isEmpty())
			{
				drop->acceptProposedAction();
				m_file->setEditText(path);
				return true;
			}
		}
	}
	return QDialog::eventFilter(watched, event);
}
