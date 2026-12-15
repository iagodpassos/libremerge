// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "FolderReportDialog.h"
#include "EngineOptions.h"
#include "FileOps.h"
#include "MessageBoxes.h"

#include "OptionsDef.h"
#include "OptionsMgr.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDropEvent>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

namespace
{

const int kHistoryMax = 20; // CSuperComboBox's DEF_MAXSIZE

QString itemsKey()
{
	return lm::reportHistoryGroup() + QStringLiteral("/Items");
}

QString emptyKey()
{
	return lm::reportHistoryGroup() + QStringLiteral("/Empty");
}

} // namespace

namespace lm
{

QStringList reportFileHistory()
{
	QStringList history;
	for (const QString &entry : QSettings().value(itemsKey()).toStringList())
		if (!entry.isEmpty() && !history.contains(entry))
			history.append(entry);
	return history;
}

bool reportFileLeftEmpty()
{
	return QSettings().value(emptyKey(), false).toBool();
}

/** CSuperComboBox::SaveState with "can be empty": what the field holds
    first, then the rest of the list without it, and whether the field
    was left empty. */
void saveReportFileHistory(const QString &text)
{
	const QString current = text.trimmed();
	QStringList history;
	if (!current.isEmpty())
		history.append(current);
	for (const QString &entry : QSettings().value(itemsKey()).toStringList())
	{
		const QString trimmed = entry.trimmed();
		if (history.size() < kHistoryMax && !trimmed.isEmpty() && !history.contains(trimmed))
			history.append(trimmed);
	}
	QSettings settings;
	settings.setValue(itemsKey(), history);
	settings.setValue(emptyKey(), current.isEmpty());
}

} // namespace lm

namespace lm
{

namespace
{
std::function<bool(FolderReportDialog *)> &dialogForTest()
{
	static std::function<bool(FolderReportDialog *)> answer;
	return answer;
}
} // namespace

bool runReportDialog(FolderReportDialog &dialog)
{
	if (dialogForTest())
		return dialogForTest()(&dialog);
	return dialog.exec() == QDialog::Accepted;
}

void setReportDialogForTest(std::function<bool(FolderReportDialog *)> answer)
{
	dialogForTest() = std::move(answer);
}

QString reportHistoryGroup()
{
	return QStringLiteral("ReportFiles");
}

ReportSettings savedReportSettings()
{
	COptionsMgr *options = GetOptionsMgr();
	ReportSettings settings;
	const int type = options->GetInt(OPT_REPORTFILES_REPORTTYPE);
	settings.type = type >= 0 && type <= 3 ? static_cast<ReportType>(type) : ReportType::CommaList;
	settings.copyToClipboard = options->GetBool(OPT_REPORTFILES_COPYTOCLIPBOARD);
	settings.openReport = options->GetBool(OPT_REPORTFILES_OPENREPORTFILE);
	settings.includeFileReport = options->GetBool(OPT_REPORTFILES_INCLUDEFILECMPREPORT);
	return settings;
}

} // namespace lm

FolderReportDialog::FolderReportDialog(QWidget *parent)
	: QDialog(parent)
{
	setObjectName(QStringLiteral("folderReportDialog"));
	setWindowModality(Qt::WindowModal);
	setWindowTitle(tr("Folder Compare Report"));
	m_settings = lm::savedReportSettings();

	auto *layout = new QVBoxLayout(this);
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
	auto *browseButton = new QPushButton(tr("Browse..."), this);
	browseButton->setAutoDefault(false);
	connect(browseButton, &QPushButton::clicked, this, &FolderReportDialog::browse);
	fileRow->addWidget(browseButton);
	layout->addLayout(fileRow);

	auto *styleRow = new QHBoxLayout;
	auto *styleLabel = new QLabel(tr("&Style:"), this);
	m_style = new QComboBox(this);
	m_style->setObjectName(QStringLiteral("reportStyle"));
	styleLabel->setBuddy(m_style);
	for (const lm::ReportType type : { lm::ReportType::CommaList, lm::ReportType::TabList,
			lm::ReportType::SimpleHtml, lm::ReportType::SimpleXml })
		m_style->addItem(lm::reportTypeName(type), static_cast<int>(type));
	styleRow->addWidget(styleLabel);
	styleRow->addWidget(m_style, 1);
	layout->addLayout(styleRow);

	// the files' own reports, linked from the rows: Simple HTML only
	m_includeFileReport = new QCheckBox(tr("&Include file compare report"), this);
	m_includeFileReport->setObjectName(QStringLiteral("reportIncludeFileReport"));
	layout->addWidget(m_includeFileReport);
	const auto syncInclude = [this]() {
		m_includeFileReport->setEnabled(
			m_style->currentData().toInt() == static_cast<int>(lm::ReportType::SimpleHtml));
	};
	connect(m_style, &QComboBox::currentIndexChanged, this, syncInclude);

	m_copyToClipboard = new QCheckBox(tr("&Copy to clipboard"), this);
	m_copyToClipboard->setObjectName(QStringLiteral("reportCopyToClipboard"));
	// a double click on it empties the report file's field
	m_copyToClipboard->installEventFilter(this);
	layout->addWidget(m_copyToClipboard);
	m_openReport = new QCheckBox(tr("Open report after &generating"), this);
	m_openReport->setObjectName(QStringLiteral("reportOpen"));
	layout->addWidget(m_openReport);

	auto *buttons = new QHBoxLayout;
	buttons->addStretch(1);
	auto *ok = new QPushButton(tr("OK"), this);
	ok->setDefault(true);
	connect(ok, &QPushButton::clicked, this, &FolderReportDialog::accept);
	auto *cancel = new QPushButton(tr("Cancel"), this);
	cancel->setAutoDefault(false);
	connect(cancel, &QPushButton::clicked, this, &FolderReportDialog::reject);
#ifdef Q_OS_MACOS
	buttons->addWidget(cancel);
	buttons->addWidget(ok);
#else
	buttons->addWidget(ok);
	buttons->addWidget(cancel);
#endif
	layout->addLayout(buttons);

	// OnInitDialog: the history in the list, the last file in the field
	// unless it was left empty; the saved style; the boxes
	const QSignalBlocker blocker(m_file);
	const QStringList history = lm::reportFileHistory();
	m_file->addItems(history);
	if (!history.isEmpty() && !lm::reportFileLeftEmpty())
		m_file->setCurrentIndex(0);
	else
		m_file->setEditText(QString());
	const int style = m_style->findData(static_cast<int>(m_settings.type));
	m_style->setCurrentIndex(style >= 0 ? style : 0);
	m_includeFileReport->setChecked(m_settings.includeFileReport);
	syncInclude();
	m_copyToClipboard->setChecked(m_settings.copyToClipboard);
	m_openReport->setChecked(m_settings.openReport);
}

void FolderReportDialog::browse()
{
	// SelectFile: the field's folder, or its folder and name; the style's
	// files first; no extension added to the name
	const QString start = m_file->currentText();
	const auto type = static_cast<lm::ReportType>(m_style->currentData().toInt());
	const QString path = lm::askSaveAsPath(this, tr("Save As"), start, lm::reportFileFilter(type));
	if (!path.isEmpty())
		m_file->setEditText(QDir::toNativeSeparators(path));
}

void FolderReportDialog::accept()
{
	const QString file = m_file->currentText();
	const bool copy = m_copyToClipboard->isChecked();
	if (file.isEmpty() && !copy)
	{
		lm::showError(this, tr("Specify an output file."));
		m_file->setFocus();
		return;
	}
	if (!file.isEmpty() && QFileInfo(file).isFile() && !lm::askOverwriteReportFile(this))
		return;

	m_settings.type = static_cast<lm::ReportType>(m_style->currentData().toInt());
	m_settings.file = file;
	m_settings.copyToClipboard = copy;
	m_settings.openReport = m_openReport->isChecked();
	// kept, and saved, while the style leaves it off
	m_settings.includeFileReport = m_includeFileReport->isChecked();
	lm::saveReportFileHistory(file);
	COptionsMgr *options = GetOptionsMgr();
	options->SaveOption(OPT_REPORTFILES_REPORTTYPE, static_cast<int>(m_settings.type));
	options->SaveOption(OPT_REPORTFILES_COPYTOCLIPBOARD, m_settings.copyToClipboard);
	options->SaveOption(OPT_REPORTFILES_OPENREPORTFILE, m_settings.openReport);
	options->SaveOption(OPT_REPORTFILES_INCLUDEFILECMPREPORT, m_settings.includeFileReport);
	QDialog::accept();
}

bool FolderReportDialog::eventFilter(QObject *watched, QEvent *event)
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
