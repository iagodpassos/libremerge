// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "PatchDialog.h"
#include "FileFilters.h"
#include "FileOps.h"
#include "Icons.h"
#include "MessageBoxes.h"
#include "WindowListWidget.h"

#include "OptionsDef.h"
#include "OptionsMgr.h"
#include "TempFile.h"
#include "DiffWrapper.h"
#include "paths.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace
{

const QString kFile1History = QStringLiteral("Files/DiffFile1");
const QString kFile2History = QStringLiteral("Files/DiffFile2");
const QString kResultHistory = QStringLiteral("Files/DiffFileResult");
const QString kContextHistory = QStringLiteral("PatchCreator/DiffContext");

/** CSuperComboBox::LoadState: the history in the list, the latest in the
    field. */
void loadHistory(QComboBox *combo, const QString &key)
{
	const QSignalBlocker blocker(combo);
	combo->clear();
	combo->addItems(lm::fileFilterHistory(key));
	combo->setCurrentIndex(combo->count() > 0 ? 0 : -1);
}

/** DDX_CBStringExact, as it sets a field: the entry of that text picked,
    or the text put in the field. */
void setFieldText(QComboBox *combo, const QString &text)
{
	const QSignalBlocker blocker(combo);
	const int index = combo->findText(text, Qt::MatchFixedString | Qt::MatchCaseSensitive);
	if (index >= 0 && !text.isEmpty())
		combo->setCurrentIndex(index);
	else
		combo->setEditText(text);
}

/** GetDlgItemInt, signed: the whole number the text starts with (spaces
    before it skipped), 0 when there is none. */
int leadingInteger(const QString &text)
{
	int position = 0;
	while (position < text.size() && text.at(position).isSpace())
		++position;
	int start = position;
	if (position < text.size() && (text.at(position) == QLatin1Char('-')
			|| text.at(position) == QLatin1Char('+')))
		++position;
	const int digits = position;
	while (position < text.size() && text.at(position).isDigit())
		++position;
	if (position == digits)
		return 0;
	bool ok = false;
	const int value = text.mid(start, position - start).toInt(&ok);
	return ok ? value : 0;
}

bool existsOrNullDevice(const QString &path)
{
	const String name = path.toStdString();
	return paths::DoesPathExist(name) != paths::DOES_NOT_EXIST || paths::IsNullDeviceName(name);
}

/** The local file a drag brings, if any (CSuperComboBox's dropped files). */
QString droppedFile(const QMimeData *data)
{
	if (data == nullptr || !data->hasUrls())
		return QString();
	for (const QUrl &url : data->urls())
		if (url.isLocalFile())
			return QDir::toNativeSeparators(url.toLocalFile());
	return QString();
}

} // namespace

PatchDialog::PatchDialog(QWidget *parent)
	: QDialog(parent)
{
	setObjectName(QStringLiteral("patchDialog"));
	setWindowModality(Qt::WindowModal);
	setWindowTitle(tr("Patch Generator"));

	auto *layout = new QVBoxLayout(this);
	auto *listLabel = new QLabel(tr("Comparisons to include:"), this);
	layout->addWidget(listLabel);
	m_list = new WindowListWidget(this);
	m_list->setObjectName(QStringLiteral("patchList"));
	m_list->setMinimumHeight(140);
	layout->addWidget(m_list, 1);
	connect(m_list, &WindowListWidget::checksChanged, this, [this]() {
		// one update for the boxes a click changed (PostMessage)
		if (m_updatePending)
			return;
		m_updatePending = true;
		QTimer::singleShot(0, this, [this]() {
			m_updatePending = false;
			updateEditControls();
		});
	});

	auto *grid = new QGridLayout;
	const auto pathField = [this](const char *name) {
		auto *combo = new QComboBox(this);
		combo->setObjectName(QLatin1String(name));
		combo->setEditable(true);
		combo->setInsertPolicy(QComboBox::NoInsert);
		combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		combo->setMinimumContentsLength(40);
		combo->lineEdit()->installEventFilter(this);
		combo->setAcceptDrops(true);
		combo->lineEdit()->setAcceptDrops(true);
		return combo;
	};
	// Browse for a file or a folder: WinMerge's dialog takes either
	// (SelectFileOrFolder); the selection screen's two items do it here
	const auto browseButton = [this](const QString &text, int field) {
		auto *button = new QToolButton(this);
		button->setText(text);
		button->setPopupMode(QToolButton::InstantPopup);
		auto *menu = new QMenu(button);
		menu->addAction(tr("File..."), this, [this, field]() { browseFile(field, false); });
		menu->addAction(tr("Folder..."), this, [this, field]() { browseFile(field, true); });
		button->setMenu(menu);
		return button;
	};

	m_file1 = pathField("patchFile1");
	auto *file1Label = new QLabel(tr("File&1:"), this);
	file1Label->setBuddy(m_file1);
	grid->addWidget(file1Label, 0, 0);
	grid->addWidget(m_file1, 0, 1);
	grid->addWidget(browseButton(tr("&Browse..."), 1), 0, 2);

	m_file2 = pathField("patchFile2");
	auto *file2Label = new QLabel(tr("File&2:"), this);
	file2Label->setBuddy(m_file2);
	grid->addWidget(file2Label, 1, 0);
	grid->addWidget(m_file2, 1, 1);
	grid->addWidget(browseButton(tr("Br&owse..."), 2), 1, 2);

	m_copyToClipboard = new QCheckBox(tr("&Copy to clipboard"), this);
	m_copyToClipboard->setObjectName(QStringLiteral("patchCopyToClipboard"));
	grid->addWidget(m_copyToClipboard, 2, 1);
	auto *swap = new QPushButton(tr("&Swap"), this);
	swap->setObjectName(QStringLiteral("patchSwap"));
	connect(swap, &QPushButton::clicked, this, &PatchDialog::swapFiles);
	grid->addWidget(swap, 2, 2);
	m_appendFile = new QCheckBox(tr("&Append to existing file"), this);
	m_appendFile->setObjectName(QStringLiteral("patchAppend"));
	grid->addWidget(m_appendFile, 3, 1);

	m_result = pathField("patchResult");
	auto *resultLabel = new QLabel(tr("&Result:"), this);
	resultLabel->setBuddy(m_result);
	grid->addWidget(resultLabel, 4, 0);
	grid->addWidget(m_result, 4, 1);
	auto *browseResultButton = new QPushButton(tr("Bro&wse..."), this);
	connect(browseResultButton, &QPushButton::clicked, this, &PatchDialog::browseResult);
	grid->addWidget(browseResultButton, 4, 2);
	grid->setColumnStretch(1, 1);
	layout->addLayout(grid);

	auto *format = new QGroupBox(tr("&Format"), this);
	auto *formatGrid = new QGridLayout(format);
	m_style = new QComboBox(format);
	m_style->setObjectName(QStringLiteral("patchStyle"));
	// diffutils' output styles, in WinMerge's order
	m_style->addItem(tr("Normal"), int(OUTPUT_NORMAL));
	m_style->addItem(tr("Context"), int(OUTPUT_CONTEXT));
	m_style->addItem(tr("Unified"), int(OUTPUT_UNIFIED));
	m_style->addItem(QStringLiteral("HTML"), int(OUTPUT_HTML));
	auto *styleLabel = new QLabel(tr("St&yle:"), format);
	styleLabel->setBuddy(m_style);
	formatGrid->addWidget(styleLabel, 0, 0);
	formatGrid->addWidget(m_style, 0, 1);
	m_context = new QComboBox(format);
	m_context->setObjectName(QStringLiteral("patchContext"));
	m_context->setEditable(true);
	m_context->setInsertPolicy(QComboBox::NoInsert);
	m_context->setEnabled(false);
	m_context->lineEdit()->installEventFilter(this);
	m_context->lineEdit()->setAcceptDrops(true);
	auto *contextLabel = new QLabel(tr("&Context:"), format);
	contextLabel->setBuddy(m_context);
	formatGrid->addWidget(contextLabel, 1, 0);
	formatGrid->addWidget(m_context, 1, 1);
	formatGrid->setColumnStretch(2, 1);
	connect(m_style, &QComboBox::activated, this, &PatchDialog::styleChanged);
	auto *formatRow = new QHBoxLayout;
	formatRow->addWidget(format);
	formatRow->addStretch(1);
	layout->addLayout(formatRow);

	m_includeCmdLine = new QCheckBox(tr("Inclu&de command line"), this);
	m_includeCmdLine->setObjectName(QStringLiteral("patchIncludeCmdLine"));
	layout->addWidget(m_includeCmdLine);
	m_openToEditor = new QCheckBox(tr("Open in e&xternal editor"), this);
	m_openToEditor->setObjectName(QStringLiteral("patchOpenToEditor"));
	layout->addWidget(m_openToEditor);

	auto *buttons = new QHBoxLayout;
	auto *defaults = new QPushButton(tr("Defaults"), this);
	defaults->setObjectName(QStringLiteral("patchDefaults"));
	defaults->setAutoDefault(false);
	connect(defaults, &QPushButton::clicked, this, &PatchDialog::setDefaults);
	buttons->addWidget(defaults);
	buttons->addStretch(1);
	auto *ok = new QPushButton(tr("OK"), this);
	ok->setDefault(true);
	connect(ok, &QPushButton::clicked, this, &PatchDialog::accept);
	auto *cancel = new QPushButton(tr("Cancel"), this);
	cancel->setAutoDefault(false);
	connect(cancel, &QPushButton::clicked, this, &PatchDialog::reject);
#ifdef Q_OS_MACOS
	buttons->addWidget(cancel);
	buttons->addWidget(ok);
#else
	buttons->addWidget(ok);
	buttons->addWidget(cancel);
#endif
	layout->addLayout(buttons);

	// what a user does in the path fields (typing, picking from the list),
	// not what the dialog sets in them
	for (int field = 1; field <= 2; ++field)
	{
		QComboBox *combo = field == 1 ? m_file1 : m_file2;
		connect(combo->lineEdit(), &QLineEdit::textEdited, this,
			[this, field]() { fileEdited(field); });
		connect(combo, &QComboBox::activated, this, [this, field]() { fileEdited(field); });
	}
}

void PatchDialog::addItem(const lm::PatchFiles &item)
{
	m_items.append(item);
}

void PatchDialog::showEvent(QShowEvent *event)
{
	initialize();
	QDialog::showEvent(event);
}

void PatchDialog::initialize()
{
	if (m_initialized)
		return;
	m_initialized = true;
	// the list, as the items came
	for (const lm::PatchFiles &item : m_items)
		m_list->addRow(item.title, item.checked, item.diffStatus >= 0
			? lm::diffImage(static_cast<lm::DiffImage>(item.diffStatus)) : QIcon());
	loadHistory(m_file1, kFile1History);
	loadHistory(m_file2, kFile2History);
	loadHistory(m_context, kContextHistory);
	loadHistory(m_result, kResultHistory);
	updateEditControls();
	// UpdateData(FALSE): the result field empty, its history in its list
	setFieldText(m_file1, m_file1Text);
	setFieldText(m_file2, m_file2Text);
	setFieldText(m_result, m_resultText);
	if (m_context->count() == 0)
	{
		const QSignalBlocker blocker(m_context);
		m_context->addItems({ QStringLiteral("0"), QStringLiteral("1"), QStringLiteral("3"),
			QStringLiteral("5"), QStringLiteral("7") });
	}
	loadSettings();
}

int PatchDialog::checkedCount() const
{
	return m_list->checkedCount();
}

void PatchDialog::updateEditControls()
{
	for (int row = 0; row < m_list->count() && row < m_items.size(); ++row)
		m_items[row].checked = m_list->isRowChecked(row);
	const int checked = checkedCount();
	if (checked == 1)
	{
		for (int row = 0; row < m_list->count(); ++row)
		{
			if (m_list->isRowChecked(row))
			{
				m_file1Text = m_items.at(row).lfile;
				m_file2Text = m_items.at(row).rfile;
				break;
			}
		}
	}
	else if (checked > 1)
	{
		m_file1Text = m_file2Text = tr("[%1 files selected]").arg(checked);
	}
	else
	{
		m_file1Text.clear();
		m_file2Text.clear();
	}
	setFieldText(m_file1, m_file1Text);
	setFieldText(m_file2, m_file2Text);
}

void PatchDialog::fileEdited(int field)
{
	if (checkedCount() == 0)
		return;
	// the other field emptied and every row cleared (ClearItems), the
	// field just changed left as it is
	setFieldText(field == 1 ? m_file2 : m_file1, QString());
	for (int row = 0; row < m_list->count(); ++row)
	{
		m_list->setRowChecked(row, false);
		if (row < m_items.size())
			m_items[row].checked = false;
	}
}

void PatchDialog::typeFileForTest(int field, const QString &text)
{
	QComboBox *combo = field == 1 ? m_file1 : m_file2;
	combo->setEditText(text);
	fileEdited(field);
}

void PatchDialog::browseFile(int field, bool folder)
{
	QComboBox *combo = field == 1 ? m_file1 : m_file2;
	const QString start = combo->currentText();
	const QString path = folder
		? QFileDialog::getExistingDirectory(this, tr("Open"), start)
		: lm::askOpenPath(this, tr("Open"), start, tr("All Files (*)"));
	if (path.isEmpty())
		return;
	setFieldText(combo, QDir::toNativeSeparators(path));
	fileEdited(field);
}

void PatchDialog::browseResult()
{
	const QString path = lm::askSaveAsPath(this, tr("Save As"), m_result->currentText(),
		tr("All Files (*)"));
	if (!path.isEmpty())
		setFieldText(m_result, QDir::toNativeSeparators(path));
}

void PatchDialog::swapFiles()
{
	const QString first = m_file1->currentText();
	setFieldText(m_file1, m_file2->currentText());
	setFieldText(m_file2, first);
	for (lm::PatchFiles &item : m_items)
		item.swapSides();
}

void PatchDialog::selectContext(const QString &text)
{
	const QSignalBlocker blocker(m_context);
	const int index = m_context->findText(text, Qt::MatchFixedString);
	if (index >= 0)
		m_context->setCurrentIndex(index);
	else
		m_context->setEditText(text);
}

void PatchDialog::styleChanged()
{
	// 3 lines of context for the styles that have it, 0 and no field for
	// Normal; upstream picked the list's third and first entries, which
	// its history reorders
	if (m_style->currentData().toInt() != OUTPUT_NORMAL)
	{
		m_context->setEnabled(true);
		selectContext(QStringLiteral("3"));
	}
	else
	{
		selectContext(QStringLiteral("0"));
		m_context->setEnabled(false);
	}
}

void PatchDialog::loadSettings()
{
	COptionsMgr *options = GetOptionsMgr();
	int style = options->GetInt(OPT_PATCHCREATOR_PATCH_STYLE);
	if (style != OUTPUT_NORMAL && style != OUTPUT_CONTEXT && style != OUTPUT_UNIFIED
		&& style != OUTPUT_HTML)
		style = OUTPUT_NORMAL;
	m_settings.outputStyle = style;
	int context = options->GetInt(OPT_PATCHCREATOR_CONTEXT_LINES);
	if (context < 0 || context > 50)
		context = 0;
	m_settings.contextLines = context;
	m_openToEditor->setChecked(options->GetBool(OPT_PATCHCREATOR_OPEN_TO_EDITOR));
	m_includeCmdLine->setChecked(options->GetBool(OPT_PATCHCREATOR_INCLUDE_CMD_LINE));
	m_copyToClipboard->setChecked(options->GetBool(OPT_PATCHCREATOR_COPY_TO_CLIPBOARD));
	m_appendFile->setChecked(options->GetBool(OPT_PATCHCREATOR_APPEND_FILE));
	updateSettings();
}

void PatchDialog::updateSettings()
{
	setFieldText(m_file1, m_file1Text);
	setFieldText(m_file2, m_file2Text);
	setFieldText(m_result, m_resultText);
	{
		const QSignalBlocker blocker(m_style);
		const int index = m_style->findData(m_settings.outputStyle);
		m_style->setCurrentIndex(index >= 0 ? index : 0);
	}
	// SelectString: the first entry that starts with the number; with
	// none, the number itself (upstream left the field's text, which OK
	// then read instead)
	const QString context = QString::number(m_settings.contextLines);
	bool found = false;
	for (int i = 0; i < m_context->count() && !found; ++i)
	{
		if (m_context->itemText(i).startsWith(context, Qt::CaseInsensitive))
		{
			const QSignalBlocker blocker(m_context);
			m_context->setCurrentIndex(i);
			found = true;
		}
	}
	if (!found)
	{
		const QSignalBlocker blocker(m_context);
		m_context->setEditText(context);
	}
	m_context->setEnabled(m_settings.outputStyle != OUTPUT_NORMAL);
}

void PatchDialog::setDefaults()
{
	m_settings.outputStyle = OUTPUT_NORMAL;
	m_settings.contextLines = 0;
	m_openToEditor->setChecked(false);
	m_includeCmdLine->setChecked(false);
	m_copyToClipboard->setChecked(false);
	m_appendFile->setChecked(false);
	updateSettings();
}

void PatchDialog::saveSettings()
{
	COptionsMgr *options = GetOptionsMgr();
	options->SaveOption(OPT_PATCHCREATOR_PATCH_STYLE, m_settings.outputStyle);
	options->SaveOption(OPT_PATCHCREATOR_CONTEXT_LINES, m_settings.contextLines);
	options->SaveOption(OPT_PATCHCREATOR_OPEN_TO_EDITOR, m_settings.openToEditor);
	options->SaveOption(OPT_PATCHCREATOR_INCLUDE_CMD_LINE, m_settings.includeCmdLine);
	options->SaveOption(OPT_PATCHCREATOR_COPY_TO_CLIPBOARD, m_settings.copyToClipboard);
	options->SaveOption(OPT_PATCHCREATOR_APPEND_FILE, m_settings.appendFile);
}

void PatchDialog::accept()
{
	initialize();
	// UpdateData(TRUE)
	m_file1Text = m_file1->currentText();
	m_file2Text = m_file2->currentText();
	m_resultText = m_result->currentText();
	m_settings.copyToClipboard = m_copyToClipboard->isChecked();
	m_settings.appendFile = m_appendFile->isChecked();
	m_settings.openToEditor = m_openToEditor->isChecked();
	m_settings.includeCmdLine = m_includeCmdLine->isChecked();
	for (int row = 0; row < m_list->count() && row < m_items.size(); ++row)
		m_items[row].checked = m_list->isRowChecked(row);

	int selectCount = checkedCount();
	// no row checked: the two fields, when one of them names a file or a
	// folder (or the null device); the other may name none
	bool typedPair = false;
	if (selectCount == 0 && (existsOrNullDevice(m_file1Text) || existsOrNullDevice(m_file2Text)))
	{
		typedPair = true;
		selectCount = 1;
	}

	m_settings.outputStyle = m_style->currentData().toInt();
	// the number of lines of context; one the dialog would not open with
	// (below 0, above 50) is none, as it opens then
	m_settings.contextLines = leadingInteger(m_context->currentText());
	if (m_settings.contextLines < 0 || m_settings.contextLines > 50)
		m_settings.contextLines = 0;

	if (!QDir::isAbsolutePath(m_resultText))
	{
		if (m_resultText.isEmpty())
		{
			// a name in this run's temp folder, which goes as LibreMerge
			// ends
			TempFile tempFile;
			tempFile.Create(_T("pat"),
				m_settings.outputStyle == OUTPUT_HTML ? _T(".html") : _T(".diff"));
			m_resultText = QString::fromStdString(tempFile.GetPath());
			setFieldText(m_result, m_resultText);
		}
		if (!QDir::isAbsolutePath(m_resultText))
		{
			lm::showError(this, tr("Output path is not absolute: %1").arg(m_resultText));
			m_result->setFocus();
			return;
		}
	}
	if (QFileInfo(m_resultText).isFile() && !m_settings.appendFile
		&& !lm::askOverwritePatchFile(this))
		return;

	// the typed pair once the checks passed: upstream added it before
	// them, and kept it on a failed OK, its next texts then ignored
	if (typedPair)
	{
		lm::PatchFiles files;
		files.lfile = m_file1Text;
		files.rfile = m_file2Text;
		m_items.append(files);
	}
	m_settings.resultFile = m_resultText;
	saveSettings();
	lm::rememberFileFilter(m_resultText, kResultHistory);
	lm::rememberFileFilter(m_context->currentText(), kContextHistory);
	// never the "[N files selected]" text
	if (selectCount <= 1)
	{
		lm::rememberFileFilter(m_file1Text, kFile1History);
		lm::rememberFileFilter(m_file2Text, kFile2History);
	}
	QDialog::accept();
}

bool PatchDialog::eventFilter(QObject *watched, QEvent *event)
{
	// a file dropped on a field (CSuperComboBox's OnDropFiles): its path
	// in the field, as if typed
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
			for (QComboBox *combo : { m_file1, m_file2, m_result, m_context })
			{
				if (watched != combo->lineEdit())
					continue;
				setFieldText(combo, path);
				if (combo == m_file1)
					fileEdited(1);
				else if (combo == m_file2)
					fileEdited(2);
			}
			return true;
		}
	}
	return QDialog::eventFilter(watched, event);
}
